// Copyright (c) 2026, The Monero Project
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without modification, are
// permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice, this list of
//    conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright notice, this list of
//    conditions and the following disclaimer in the documentation and/or other materials
//    provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its contributors may be
//    used to endorse or promote products derived from this software without specific prior
//    written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
// EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
// THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT
// OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
// HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR
// TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
// SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

// Fuzzes the wallet's daemon RPC response handling (NodeRPCProxy): a stub HTTP client
// feeds attacker-controlled JSON-RPC response bodies into invoke_http_json_rpc, driving
// the typed deserialization of daemon replies (get_version, get_info, hard_fork_info,
// fee estimates, get_transactions, block headers, ...) exactly as a hostile daemon
// would deliver them.  The fuzzed reply is routed in full to one selected endpoint;
// every prerequisite call receives a minimal valid reply generated from the typed
// response structs, so the selected endpoint is always reached.

#include <cstdint>
#include <map>
#include <string>

#include "include_base_utils.h"
#include "net/abstract_http_client.h"
#include "net/jsonrpc_structs.h"
#include "rpc/core_rpc_server_commands_defs.h"
#include "storages/portable_storage_template_helper.h"
#include "wallet/node_rpc_proxy.h"
#include "fuzzer/FuzzedDataProvider.h"
#include "fuzzer.h"

namespace
{
  // JSON-RPC endpoints NodeRPCProxy uses, in the order the driver calls them.
  constexpr unsigned kNumEndpoints = 5;
  const char *endpoint_method(unsigned endpoint)
  {
    static const char *const methods[] = {
        "get_version", "get_info", "hard_fork_info", "get_fee_estimate", "getblockheaderbyheight"};
    return methods[endpoint];
  }

  template<typename T>
  std::string json_rpc_reply()
  {
    epee::json_rpc::response<T, epee::json_rpc::dummy_error> rsp{};
    rsp.jsonrpc = "2.0";
    return epee::serialization::store_t_to_json(rsp, 0, false);
  }

  template<typename T>
  std::string json_object()
  {
    T obj{};
    return epee::serialization::store_t_to_json(obj, 0, false);
  }

  // Extract the JSON-RPC method name from a request body.
  std::string request_method(const boost::string_ref body)
  {
    const std::string text = body.to_string();
    const std::string needle = "\"method\":\"";
    const auto pos = text.find(needle);
    if (pos == std::string::npos)
      return std::string();
    const auto end = text.find('"', pos + needle.size());
    if (end == std::string::npos)
      return std::string();
    return text.substr(pos + needle.size(), end - (pos + needle.size()));
  }

  class stub_http_client final : public epee::net_utils::http::abstract_http_client
  {
  public:
    stub_http_client(const unsigned selected, std::string reply)
      : m_selected(selected), m_reply(std::move(reply))
    {
      m_canned[0] = json_rpc_reply<cryptonote::COMMAND_RPC_GET_VERSION::response>();
      m_canned[1] = json_rpc_reply<cryptonote::COMMAND_RPC_GET_INFO::response>();
      m_canned[2] = json_rpc_reply<cryptonote::COMMAND_RPC_HARD_FORK_INFO::response>();
      m_canned[3] = json_rpc_reply<cryptonote::COMMAND_RPC_GET_BASE_FEE_ESTIMATE::response>();
      m_canned[4] = json_rpc_reply<cryptonote::COMMAND_RPC_GET_BLOCK_HEADER_BY_HEIGHT::response>();
      m_canned_txs = json_object<cryptonote::COMMAND_RPC_GET_TRANSACTIONS::response>();
    }

    bool set_proxy(const std::string &/*address*/) override { return true; }
    void set_server(std::string /*host*/, std::string /*port*/,
        std::optional<epee::net_utils::http::login> /*user*/,
        epee::net_utils::ssl_options_t /*ssl_options*/) override {}
    void set_auto_connect(bool /*auto_connect*/) override {}
    bool connect(std::chrono::milliseconds /*timeout*/) override { return true; }
    bool disconnect() override { return true; }
    bool is_connected(bool * /*ssl*/ = NULL) override { return true; }
    bool invoke(const boost::string_ref uri, const boost::string_ref /*method*/,
        const boost::string_ref body, std::chrono::milliseconds /*timeout*/,
        const epee::net_utils::http::http_response_info **ppresponse_info = NULL,
        const epee::net_utils::http::fields_list & /*additional_params*/ =
            epee::net_utils::http::fields_list()) override
    {
      if (ppresponse_info)
      {
        m_ri.clear();
        m_ri.m_response_code = 200;
        m_ri.m_mime_tipe = "application/json";
        // Route by JSON-RPC method (by URI for the plain /gettransactions
        // call): the selected endpoint receives the complete fuzzed reply,
        // every prerequisite call a minimal valid reply.
        if (uri == "/gettransactions")
        {
          m_ri.m_body = m_canned_txs;
        }
        else
        {
          const std::string method = request_method(body);
          for (unsigned e = 0; e < kNumEndpoints; ++e)
          {
            if (method == endpoint_method(e))
            {
              m_ri.m_body = e == m_selected ? m_reply : m_canned[e];
              break;
            }
          }
          if (m_ri.m_body.empty())
            m_ri.m_body = "{}";
        }
        *ppresponse_info = &m_ri;
      }
      return true;
    }
    bool invoke_get(const boost::string_ref uri, std::chrono::milliseconds timeout,
        const std::string &body = std::string(),
        const epee::net_utils::http::http_response_info **ppresponse_info = NULL,
        const epee::net_utils::http::fields_list &additional_params =
            epee::net_utils::http::fields_list()) override
    {
      return invoke(uri, "GET", body, timeout, ppresponse_info, additional_params);
    }
    uint64_t get_bytes_sent() const override { return 0; }
    uint64_t get_bytes_received() const override { return 0; }

  private:
    unsigned m_selected;
    std::string m_reply;
    std::string m_canned[kNumEndpoints];
    std::string m_canned_txs;
    epee::net_utils::http::http_response_info m_ri;
  };
} // anonymous namespace

BEGIN_INIT_SIMPLE_FUZZER()
END_INIT_SIMPLE_FUZZER()

BEGIN_SIMPLE_FUZZER()
  FuzzedDataProvider fdp(buf, len);

  // Configuration from the back: which JSON-RPC endpoint receives the complete
  // fuzzed reply (index into endpoint_method()).
  const unsigned selected = fdp.ConsumeIntegralInRange<unsigned>(0, kNumEndpoints - 1);
  const std::string reply = fdp.ConsumeRemainingBytesAsString();

  boost::recursive_mutex mutex;
  stub_http_client client(selected, reply);
  tools::NodeRPCProxy proxy(client, mutex);

  // Drive the getters; the stub's canned replies satisfy every prerequisite
  // call, so the selected endpoint always receives the fuzzed body and runs
  // its typed deserialization.  Errors are reported as optional strings
  // (documented behavior) and simply consumed here.
  try
  {
    uint32_t rpc_version = 0;
    std::vector<std::pair<uint8_t, uint64_t>> hard_forks;
    uint64_t height = 0, target_height = 0;
    boost::optional<std::string> err = proxy.get_rpc_version(rpc_version, hard_forks, height, target_height);
    err = proxy.get_height(height);
    err = proxy.get_target_height(height);
    uint64_t weight_limit = 0;
    err = proxy.get_block_weight_limit(weight_limit);
    uint64_t adjusted_time = 0;
    err = proxy.get_adjusted_time(adjusted_time);
    uint64_t earliest_height = 0;
    for (uint8_t v = 1; v <= 2; ++v)
      err = proxy.get_earliest_height(v, earliest_height);
    uint64_t fee = 0;
    err = proxy.get_dynamic_base_fee_estimate(4, fee);
    std::vector<uint64_t> fees;
    err = proxy.get_dynamic_base_fee_estimate_2021_scaling(4, fees);
    uint64_t fee_quantization_mask = 0;
    err = proxy.get_fee_quantization_mask(fee_quantization_mask);
    std::vector<crypto::hash> txids(2);
    err = proxy.get_transactions(txids,
        [](const cryptonote::COMMAND_RPC_GET_TRANSACTIONS::request &,
           const cryptonote::COMMAND_RPC_GET_TRANSACTIONS::response &, bool) {});
    cryptonote::block_header_response block_header;
    err = proxy.get_block_header_by_height(1, block_header);
    (void)err;
  }
  catch (...) {}
END_SIMPLE_FUZZER()
