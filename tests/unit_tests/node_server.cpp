// Copyright (c) 2014-2024, The Monero Project
// 
// All rights reserved.
// 
// Redistribution and use in source and binary forms, with or without modification, are
// permitted provided that the following conditions are met:
// 
// 1. Redistributions of source code must retain the above copyright notice, this list of
//    conditions and the following disclaimer.
// 
// 2. Redistributions in binary form must reproduce the above copyright notice, this list
//    of conditions and the following disclaimer in the documentation and/or other
//    materials provided with the distribution.
// 
// 3. Neither the name of the copyright holder nor the names of its contributors may be
//    used to endorse or promote products derived from this software without specific
//    prior written permission.
// 
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
// EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
// THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
// PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
// STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
// THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
//
// Parts of this file are originally copyright (c) 2012-2013 The Cryptonote developers

#include "gtest/gtest.h"
#include "cryptonote_core/cryptonote_core.h"
#include "p2p/net_node.h"
#include "p2p/net_node.inl"
#include "cryptonote_core/i_core_events.h"
#include "cryptonote_protocol/cryptonote_protocol_handler.h"
#include "cryptonote_protocol/cryptonote_protocol_handler.inl"
#include "net/i2p_address.h"
#include "net/tor_address.h"
#include "storages/portable_storage_template_helper.h"
#include "unit_tests_utils.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <ctime>
#include <thread>

#define MAKE_IPV4_ADDRESS(a,b,c,d) epee::net_utils::ipv4_network_address{MAKE_IP(a,b,c,d),0}
#define MAKE_IPV4_ADDRESS_PORT(a,b,c,d,e) epee::net_utils::ipv4_network_address{MAKE_IP(a,b,c,d),e}
#define MAKE_IPV4_SUBNET(a,b,c,d,e) epee::net_utils::ipv4_network_subnet{MAKE_IP(a,b,c,d),e}

namespace
{
  epee::net_utils::network_address make_ipv6(const char* ip)
  {
    return epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6(ip), 18080};
  }

  boost::filesystem::path create_temp_dir()
  {
    boost::system::error_code ec;
    auto path = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("daemon-%%%%%%%%%%%%%%%%", ec);
    if (ec)
      return boost::filesystem::path{};
    auto success = boost::filesystem::create_directory(path, ec);
    if (!ec && success)
      return path;
    return boost::filesystem::path{};
  }

  epee::net_utils::ipv6_network_address make_ipv6_address(const char *address)
  {
    return {boost::asio::ip::make_address_v6(address), 0};
  }

  epee::net_utils::ipv6_network_subnet make_ipv6_subnet(const char *address, uint8_t mask)
  {
    return {boost::asio::ip::make_address_v6(address), mask};
  }
}

namespace cryptonote {
  class blockchain_storage
  {
  public:
    bool have_tx(const crypto::hash &id) const { return false; }
  };
}

class test_core : public cryptonote::i_core_events
{
public:
  virtual bool is_synchronized() const final { return true; }
  void on_synchronized(){}
  void safesyncmode(const bool){}
  uint64_t current_height = 1;
  virtual uint64_t get_current_blockchain_height() const final {return current_height;}
  void set_target_blockchain_height(uint64_t) {}
  bool init(const boost::program_options::variables_map& vm) {return true ;}
  bool deinit(){return true;}
  bool get_short_chain_history(std::list<crypto::hash>& ids, uint64_t& current_height) const { return true; }
  bool have_sync_top = false;
  crypto::hash sync_top = crypto::null_hash;
  bool have_block(const crypto::hash& id, int *where = NULL) const
  {
    if (have_sync_top && id == sync_top)
    {
      if (where)
        *where = HAVE_BLOCK_MAIN_CHAIN;
      return true;
    }
    return false;
  }
  bool have_block_unlocked(const crypto::hash& id, int *where = NULL) const { return have_block(id, where); }
  void get_blockchain_top(uint64_t& height, crypto::hash& top_id) const
  {
    height = 0;
    top_id = have_sync_top ? sync_top : crypto::null_hash;
  }
  bool handle_incoming_tx(const cryptonote::blobdata& tx_blob, cryptonote::transaction& tx, crypto::hash& txid, cryptonote::tx_verification_context& tvc, cryptonote::relay_method tx_relay, bool relayed) { return true; }
  bool handle_single_incoming_block(const cryptonote::blobdata& block_blob, const cryptonote::block *b, cryptonote::block_verification_context& bvc, cryptonote::pool_supplement& extra_block_txs, bool update_miner_blocktemplate = true) { return true; }
  bool handle_incoming_block(const cryptonote::blobdata& block_blob, const cryptonote::block *block, cryptonote::block_verification_context& bvc, bool update_miner_blocktemplate = true) { return true; }
  bool handle_incoming_block(const cryptonote::blobdata& block_blob, const cryptonote::block *block, cryptonote::block_verification_context& bvc, cryptonote::pool_supplement& extra_block_txs, bool update_miner_blocktemplate = true) { return true; }
  void pause_mine(){}
  void resume_mine(){}
  bool on_idle(){return true;}
  bool find_blockchain_supplement(const std::list<crypto::hash>& qblock_ids, bool clip_pruned, cryptonote::NOTIFY_RESPONSE_CHAIN_ENTRY::request& resp){return true;}
  bool handle_get_objects(cryptonote::NOTIFY_REQUEST_GET_OBJECTS::request& arg, cryptonote::NOTIFY_RESPONSE_GET_OBJECTS::request& rsp, cryptonote::cryptonote_connection_context& context){return true;}
  cryptonote::blockchain_storage &get_blockchain_storage() { throw std::runtime_error("Called invalid member function: please never call get_blockchain_storage on the TESTING class test_core."); }
  bool prepare_handle_incoming_blocks(const std::vector<cryptonote::block_complete_entry>  &blocks_entry, std::vector<cryptonote::block> &blocks) { return true; }
  bool cleanup_handle_incoming_blocks(bool force_sync = false) { return true; }
  bool check_incoming_block_size(const cryptonote::blobdata& block_blob) const { return true; }
  bool update_checkpoints(const bool skip_dns = false) { return true; }
  uint64_t get_target_blockchain_height() const { return 1; }
  size_t get_block_sync_size(uint64_t height, const uint64_t max_average_of_blocksize_in_queue = 0) const { return BLOCKS_SYNCHRONIZING_DEFAULT_COUNT; }
  bool is_block_sync_size_adaptive() const { return false; }
  virtual void on_transactions_relayed(epee::span<const cryptonote::blobdata> tx_blobs, cryptonote::relay_method tx_relay) {}
  cryptonote::network_type get_nettype() const { return cryptonote::MAINNET; }
  bool get_pool_transaction(const crypto::hash& id, cryptonote::blobdata& tx_blob, cryptonote::relay_category tx_category) const { return false; }
  bool pool_has_tx(const crypto::hash &txid, cryptonote::relay_category tx_category = cryptonote::relay_category::legacy) const { return false; }
  bool get_blocks(uint64_t start_offset, size_t count, std::vector<std::pair<cryptonote::blobdata, cryptonote::block>>& blocks, std::vector<cryptonote::blobdata>& txs) const { return false; }
  bool get_transactions(const std::vector<crypto::hash>& txs_ids, std::vector<cryptonote::blobdata>& txs, std::vector<crypto::hash>& missed_txs, bool pruned = false) const { return false; }
  bool get_transactions(const std::vector<crypto::hash>& txs_ids, std::vector<cryptonote::transaction>& txs, std::vector<crypto::hash>& missed_txs) const { return false; }
  bool get_block_by_hash(const crypto::hash &h, cryptonote::block &blk, bool *orphan = NULL) const { return false; }
  uint8_t get_ideal_hard_fork_version() const { return 0; }
  uint8_t get_ideal_hard_fork_version(uint64_t height) const { return 0; }
  uint8_t get_hard_fork_version(uint64_t height) const { return 0; }
  uint64_t get_earliest_ideal_height_for_version(uint8_t version) const { return 0; }
  cryptonote::difficulty_type get_block_cumulative_difficulty(uint64_t height) const { return 0; }
  uint64_t prevalidate_block_hashes(uint64_t height, const std::vector<crypto::hash> &hashes, const std::vector<uint64_t> &weights) { return 0; }
  bool pad_transactions() { return false; }
  uint32_t get_blockchain_pruning_seed() const { return 0; }
  bool prune_blockchain(uint32_t pruning_seed = 0) { return true; }
  bool is_within_compiled_block_hash_area(uint64_t height) const { return false; }
  bool has_block_weights(uint64_t height, uint64_t nblocks) const { return false; }
  bool check_block_weights(uint64_t height, const std::vector<cryptonote::block_complete_entry> &blocks) const { return false; }
  bool get_txpool_complement(std::vector<crypto::hash> hashes, std::vector<crypto::hash> &inv_txes) { return false; }
  bool get_pool_transaction_hashes(std::vector<crypto::hash>& txs, bool include_unrelayed_txes = true) const { return false; }
  crypto::hash get_block_id_by_height(uint64_t height) const { return crypto::null_hash; }
  void stop() {}
};

typedef nodetool::node_server<cryptonote::t_cryptonote_protocol_handler<test_core>> Server;

namespace
{
  class known_top_test_core : public test_core
  {
  public:
    crypto::hash main_top{};
    crypto::hash alt_top{};
    crypto::hash invalid_top{};
    bool alt_disappears = false;
    uint64_t target_height = 0;
    mutable unsigned int block_lookups = 0;
    mutable unsigned int hash_lookups = 0;

    known_top_test_core()
    {
      main_top.data[0] = 1;
      alt_top.data[0] = 2;
      invalid_top.data[0] = 3;
    }

    bool have_block(const crypto::hash& id, int *where = NULL) const
    {
      if (id == main_top || id == alt_top || id == invalid_top)
      {
        if (where)
          *where = id == main_top ? HAVE_BLOCK_MAIN_CHAIN : id == alt_top ? HAVE_BLOCK_ALT_CHAIN : HAVE_BLOCK_INVALID;
        return true;
      }
      return false;
    }

    bool have_block_unlocked(const crypto::hash& id, int *where = NULL) const { return have_block(id, where); }

    bool get_block_by_hash(const crypto::hash& id, cryptonote::block& block, bool *orphan = NULL) const
    {
      ++block_lookups;
      if (id != main_top && (id != alt_top || alt_disappears))
        return false;
      block.miner_tx.vin.push_back(cryptonote::txin_gen{id == main_top ? 0u : 8u});
      if (orphan)
        *orphan = id == alt_top;
      return true;
    }

    uint64_t get_target_blockchain_height() const { return target_height; }
    void set_target_blockchain_height(uint64_t height) { target_height = height; }
    void get_blockchain_top(uint64_t& height, crypto::hash& top_id) const { height = 0; top_id = main_top; }
    crypto::hash get_block_id_by_height(uint64_t height) const
    {
      ++hash_lookups;
      return height == 0 ? main_top : crypto::null_hash;
    }
  };

  struct known_top_test_p2p : nodetool::p2p_endpoint_stub<cryptonote::cryptonote_connection_context>
  {
    unsigned fail_score = 0;

    bool add_host_fail(const epee::net_utils::network_address&, unsigned score) override
    {
      fail_score += score;
      return true;
    }
  };

  struct known_top_result
  {
    bool accepted;
    cryptonote::cryptonote_connection_context::state state;
    unsigned fail_score;
  };

  known_top_result process_known_top(known_top_test_core& core, const crypto::hash& top, uint64_t height, bool initial, bool hidden = false)
  {
    known_top_test_p2p p2p;
    cryptonote::t_cryptonote_protocol_handler<known_top_test_core> handler{core, &p2p};
    cryptonote::cryptonote_connection_context context;
    const epee::net_utils::network_address address = hidden
      ? epee::net_utils::network_address{net::tor_address::unknown()}
      : epee::net_utils::network_address{MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 1, 18080)};
    static_cast<epee::net_utils::connection_context_base&>(context) =
      epee::net_utils::connection_context_base{boost::uuids::uuid{}, address, false, false};
    if (!initial)
      context.set_state_normal();
    cryptonote::CORE_SYNC_DATA data{};
    data.top_id = top;
    data.current_height = height;
    const bool accepted = handler.process_payload_sync_data(data, context, initial);
    return {accepted, context.m_state, p2p.fail_score};
  }
}

TEST(cryptonote_protocol_handler, pending_request_timeout_grace)
{
  test_core core;
  known_top_test_p2p p2p;
  cryptonote::t_cryptonote_protocol_handler<test_core> handler{core, &p2p};
  cryptonote::cryptonote_connection_context context;
  constexpr auto response = cryptonote::NOTIFY_RESPONSE_GET_OBJECTS::ID;
  context.m_state = cryptonote::cryptonote_connection_context::state_synchronizing;
  context.m_expect_response = response;
  context.m_last_request_time = boost::posix_time::microsec_clock::universal_time() - boost::posix_time::minutes(1);
  const auto timeout = [&] {
    ++context.m_callback_request_count;
    context.m_idle_peer_notification = true;
    return handler.on_callback(context);
  };

  ASSERT_TRUE(timeout());
  ASSERT_FALSE(context.m_last_request_timeout.is_not_a_date_time());
  EXPECT_EQ(context.m_expect_response, response);
  EXPECT_EQ(context.m_score, 0);
  context.m_last_request_timeout = context.m_last_request_time;
  EXPECT_FALSE(timeout());
  EXPECT_EQ(p2p.fail_score, 5u);
}

TEST(cryptonote_protocol_handler, known_top_height_matches_main_chain)
{
  known_top_test_core core;
  const auto result = process_known_top(core, core.main_top, 1, true);
  EXPECT_TRUE(result.accepted);
  EXPECT_EQ(result.state, cryptonote::cryptonote_connection_context::state_normal);
  EXPECT_EQ(result.fail_score, 0u);
  EXPECT_EQ(core.block_lookups, 0u);
  EXPECT_EQ(core.hash_lookups, 1u);
}

TEST(cryptonote_protocol_handler, known_top_height_matches_alt_chain)
{
  known_top_test_core core;
  const auto result = process_known_top(core, core.alt_top, 9, true);
  EXPECT_TRUE(result.accepted);
  EXPECT_EQ(result.state, cryptonote::cryptonote_connection_context::state_normal);
  EXPECT_EQ(result.fail_score, 0u);
  EXPECT_EQ(core.block_lookups, 1u);
}

TEST(cryptonote_protocol_handler, known_top_height_mismatch_is_rejected)
{
  known_top_test_core core;
  const auto main = process_known_top(core, core.main_top, 1000, true);
  EXPECT_FALSE(main.accepted);
  EXPECT_EQ(main.fail_score, 5u);
  EXPECT_EQ(core.hash_lookups, 0u);
  const auto alt_high = process_known_top(core, core.alt_top, 1000, false);
  EXPECT_FALSE(alt_high.accepted);
  EXPECT_EQ(alt_high.fail_score, 5u);
  const auto alt_low = process_known_top(core, core.alt_top, 1, false);
  EXPECT_FALSE(alt_low.accepted);
  EXPECT_EQ(alt_low.fail_score, 5u);
}

TEST(cryptonote_protocol_handler, hidden_peer_known_top_is_not_rejected)
{
  known_top_test_core core;
  const auto invalid = process_known_top(core, core.invalid_top, 1000, true, true);
  EXPECT_TRUE(invalid.accepted);
  EXPECT_EQ(invalid.state, cryptonote::cryptonote_connection_context::state_normal);
  EXPECT_EQ(invalid.fail_score, 0u);

  const auto alt = process_known_top(core, core.alt_top, 1000, true, true);
  EXPECT_TRUE(alt.accepted);
  EXPECT_EQ(alt.state, cryptonote::cryptonote_connection_context::state_normal);
  EXPECT_EQ(alt.fail_score, 0u);
  EXPECT_EQ(core.block_lookups, 0u);
}

TEST(cryptonote_protocol_handler, invalid_known_top_is_rejected)
{
  known_top_test_core core;
  const auto high = process_known_top(core, core.invalid_top, 1000, true);
  EXPECT_FALSE(high.accepted);
  EXPECT_EQ(high.fail_score, 1u);
  const auto low = process_known_top(core, core.invalid_top, 1, true);
  EXPECT_FALSE(low.accepted);
  EXPECT_EQ(low.fail_score, 1u);
}

TEST(cryptonote_protocol_handler, disappeared_alt_top_is_not_rejected)
{
  known_top_test_core core;
  core.alt_disappears = true;
  const auto result = process_known_top(core, core.alt_top, 9, false);
  EXPECT_TRUE(result.accepted);
  EXPECT_EQ(result.state, cryptonote::cryptonote_connection_context::state_synchronizing);
  EXPECT_EQ(result.fail_score, 0u);
  EXPECT_EQ(core.target_height, 9u);
}

TEST(cryptonote_protocol_handler, unknown_top_starts_synchronizing)
{
  known_top_test_core core;
  const auto result = process_known_top(core, crypto::null_hash, 9, true);
  EXPECT_TRUE(result.accepted);
  EXPECT_EQ(result.state, cryptonote::cryptonote_connection_context::state_synchronizing);
  EXPECT_EQ(result.fail_score, 0u);
}

TEST(node_server, anonymous_inbound_bind_port)
{
  const auto parse = [](const char* bind) {
    boost::program_options::options_description options("Command line options");
    Server::init_options(options);

    const std::string inbound = std::string{"vww6ybal4bd7szmgncyruucpgfkqahzddi37ktceo3ah7ngmcopnpyyd.onion:18083,"} + bind;
    const char* argv[] = {"unit_tests", "--anonymous-inbound", inbound.c_str()};
    boost::program_options::variables_map vm;
    boost::program_options::store(boost::program_options::parse_command_line(3, argv, options), vm);
    boost::program_options::notify(vm);
    return nodetool::get_anonymous_inbounds(vm);
  };

  const auto port_only = parse("18083");
  ASSERT_TRUE(port_only);
  ASSERT_EQ(1, port_only->size());
  EXPECT_EQ("127.0.0.1", port_only->front().local_ip);
  EXPECT_EQ("18083", port_only->front().local_port);

  const auto explicit_address = parse("127.0.0.2:18084");
  ASSERT_TRUE(explicit_address);
  ASSERT_EQ(1, explicit_address->size());
  EXPECT_EQ("127.0.0.2", explicit_address->front().local_ip);
  EXPECT_EQ("18084", explicit_address->front().local_port);

  EXPECT_FALSE(parse("invalid"));
  EXPECT_FALSE(parse("65536"));
}

TEST(node_server, timed_sync_delays_anonymous_peerlist_until_synchronized)
{
  using context_t = nodetool::p2p_connection_context_t<cryptonote::cryptonote_connection_context>;
  using timed_sync = nodetool::COMMAND_TIMED_SYNC_T<cryptonote::CORE_SYNC_DATA>;

  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, nullptr);
  Server server(cprotocol);
  cprotocol.set_p2p_endpoint(&server);
  auto& zone = server.add_zone(epee::net_utils::zone::tor);

  const auto our_address = epee::net_utils::network_address{
    MONERO_UNWRAP(net::tor_address::make("vww6ybal4bd7szmgncyruucpgfkqahzddi37ktceo3ah7ngmcopnpyyd.onion", 18080))};
  const auto remote_address = epee::net_utils::network_address{
    MONERO_UNWRAP(net::tor_address::make("zpv4fa3szgel7vf6jdjeugizdclq2vzkelscs2bhbgnlldzzggcen3ad.onion", 18080))};
  const auto other_address = epee::net_utils::network_address{
    MONERO_UNWRAP(net::tor_address::make("zbjkbsxc5munw3qusl7j2hpcmikhqocdf4pqhnhtpzw5nt5jrmofptid.onion", 18080))};
  const auto other_address2 = epee::net_utils::network_address{
    MONERO_UNWRAP(net::tor_address::make("plowsof3t5hogddwabaeiyrno25efmzfxyro2vligremt7sxpsclfaid.onion", 18080))};
  zone.set_our_address(our_address);

  auto invoke_timed_sync = [&](const epee::net_utils::network_address& remote, context_t& context) {
    static_cast<epee::net_utils::connection_context_base&>(context) =
      epee::net_utils::connection_context_base{boost::uuids::uuid{}, remote, false, false};
    context.set_state_normal();
    const timed_sync::request request{};
    const epee::byte_slice in = epee::serialization::store_t_to_binary(request);
    epee::byte_stream out;
    auto& commands = static_cast<epee::levin::levin_commands_handler<context_t>&>(server);
    EXPECT_EQ(commands.invoke(timed_sync::ID, {in.data(), in.size()}, out, context), 1);
    timed_sync::response response{};
    EXPECT_TRUE(epee::serialization::load_t_from_binary(response, {out.data(), out.size()}));
    return response;
  };

  context_t empty_context;
  auto response = invoke_timed_sync(remote_address, empty_context);
  EXPECT_TRUE(response.local_peerlist_new.empty());

  nodetool::peerlist_entry other_peer{};
  other_peer.adr = other_address;
  other_peer.id = 2;
  ASSERT_TRUE(zone.m_peerlist.append_with_peer_white(other_peer));
  nodetool::peerlist_entry other_peer2{};
  other_peer2.adr = other_address2;
  other_peer2.id = 4;
  ASSERT_TRUE(zone.m_peerlist.append_with_peer_white(other_peer2));

  response = invoke_timed_sync(remote_address, empty_context);
  EXPECT_TRUE(response.local_peerlist_new.empty());
  EXPECT_TRUE(empty_context.sent_addresses.empty());

  zone.set_our_address(epee::net_utils::network_address{});
  context_t no_address_context;
  response = invoke_timed_sync(remote_address, no_address_context);
  EXPECT_TRUE(response.local_peerlist_new.empty());
  EXPECT_TRUE(no_address_context.sent_addresses.empty());
  zone.set_our_address(our_address);

  cprotocol.set_no_sync(true);
  context_t no_sync_context;
  response = invoke_timed_sync(remote_address, no_sync_context);
  EXPECT_EQ(std::count_if(response.local_peerlist_new.begin(), response.local_peerlist_new.end(),
    [&](const auto& peer) { return peer.adr.is_same_host(our_address); }), 1);
  EXPECT_EQ(no_sync_context.sent_addresses.count(other_address) + no_sync_context.sent_addresses.count(other_address2), 2u);
  cprotocol.set_no_sync(false);

  pr_core.have_sync_top = true;
  pr_core.sync_top.data[0] = 4;
  cryptonote::CORE_SYNC_DATA sync_data{};
  sync_data.current_height = 1;
  sync_data.top_id = pr_core.sync_top;
  cryptonote::cryptonote_connection_context sync_context;
  static_cast<epee::net_utils::connection_context_base&>(sync_context) =
    epee::net_utils::connection_context_base{boost::uuids::uuid{}, remote_address, false, false};
  sync_context.set_state_normal();
  ASSERT_TRUE(cprotocol.process_payload_sync_data(sync_data, sync_context, true));

  response = invoke_timed_sync(remote_address, empty_context);
  ASSERT_EQ(response.local_peerlist_new.size(), 3u);
  EXPECT_EQ(std::count_if(response.local_peerlist_new.begin(), response.local_peerlist_new.end(),
    [&](const auto& peer) { return peer.adr.is_same_host(our_address); }), 1);
  EXPECT_EQ(empty_context.sent_addresses.count(other_address) + empty_context.sent_addresses.count(other_address2), 2u);
  EXPECT_EQ(empty_context.sent_addresses.count(our_address), 1u);

  zone.set_our_address(epee::net_utils::network_address{});
  context_t synchronized_no_address_context;
  response = invoke_timed_sync(remote_address, synchronized_no_address_context);
  ASSERT_EQ(response.local_peerlist_new.size(), 2u);
  EXPECT_EQ(std::count_if(response.local_peerlist_new.begin(), response.local_peerlist_new.end(),
    [&](const auto& peer) { return peer.adr.is_same_host(our_address); }), 0);
  zone.set_our_address(our_address);

  ASSERT_TRUE(zone.m_peerlist.remove_from_peer_white(other_peer));
  ASSERT_TRUE(zone.m_peerlist.remove_from_peer_white(other_peer2));

  nodetool::peerlist_entry remote_peer{};
  remote_peer.adr = epee::net_utils::network_address{
    MONERO_UNWRAP(net::tor_address::make("zpv4fa3szgel7vf6jdjeugizdclq2vzkelscs2bhbgnlldzzggcen3ad.onion", 28080))};
  remote_peer.id = 1;
  ASSERT_TRUE(zone.m_peerlist.append_with_peer_white(remote_peer));
  context_t remote_only_context;
  response = invoke_timed_sync(remote_address, remote_only_context);
  ASSERT_EQ(response.local_peerlist_new.size(), 1u);
  EXPECT_EQ(response.local_peerlist_new.front().adr, remote_peer.adr);
  EXPECT_EQ(std::count_if(response.local_peerlist_new.begin(), response.local_peerlist_new.end(),
    [&](const auto& peer) { return peer.adr.is_same_host(our_address); }), 0);

  ASSERT_TRUE(zone.m_peerlist.remove_from_peer_white(remote_peer));
  ASSERT_TRUE(zone.m_peerlist.append_with_peer_white(other_peer));
  context_t sent_context;
  sent_context.sent_addresses.insert(other_address);
  response = invoke_timed_sync(remote_address, sent_context);
  EXPECT_TRUE(response.local_peerlist_new.empty());

  ASSERT_TRUE(zone.m_peerlist.remove_from_peer_white(other_peer));
  nodetool::peerlist_entry our_peer{};
  our_peer.adr = epee::net_utils::network_address{
    MONERO_UNWRAP(net::tor_address::make("vww6ybal4bd7szmgncyruucpgfkqahzddi37ktceo3ah7ngmcopnpyyd.onion", 28080))};
  our_peer.id = 3;
  ASSERT_TRUE(zone.m_peerlist.append_with_peer_white(our_peer));
  context_t our_only_context;
  response = invoke_timed_sync(remote_address, our_only_context);
  EXPECT_TRUE(response.local_peerlist_new.empty());

  ASSERT_TRUE(zone.m_peerlist.remove_from_peer_white(our_peer));
  ASSERT_TRUE(zone.m_peerlist.append_with_peer_white(other_peer));
  context_t mixed_context;
  response = invoke_timed_sync(remote_address, mixed_context);
  ASSERT_EQ(response.local_peerlist_new.size(), 2u);
  EXPECT_EQ(std::count_if(response.local_peerlist_new.begin(), response.local_peerlist_new.end(),
    [&](const auto& peer) { return peer.adr == our_address; }), 1);
  EXPECT_EQ(std::count_if(response.local_peerlist_new.begin(), response.local_peerlist_new.end(),
    [&](const auto& peer) { return peer.adr == other_address; }), 1);

  response = invoke_timed_sync(remote_address, mixed_context);
  EXPECT_TRUE(response.local_peerlist_new.empty());

  auto& i2p_zone = server.add_zone(epee::net_utils::zone::i2p);
  const auto i2p_our_address = epee::net_utils::network_address{
    MONERO_UNWRAP(net::i2p_address::make("vww6ybal4bd7szmgncyruucpgfkqahzddi37ktceo3ah7ngmcopn.b32.i2p:18080"))};
  const auto i2p_remote_address = epee::net_utils::network_address{
    MONERO_UNWRAP(net::i2p_address::make("xmrto2bturnore26xmrto2bturnore26xmrto2bturnore26xmr2.b32.i2p:18080"))};
  i2p_zone.set_our_address(i2p_our_address);
  context_t i2p_context;
  response = invoke_timed_sync(i2p_remote_address, i2p_context);
  EXPECT_TRUE(response.local_peerlist_new.empty());
}

namespace
{
  struct tx_relay_test_core : test_core
  {
    cryptonote::blockchain_storage storage;
    size_t handled_txs = 0;
    cryptonote::relay_method incoming_method = cryptonote::relay_method::none;
    bool incoming_relayed = false;
    std::vector<bool> tx_results;
    bool known_top = false;
    uint64_t target_height = 1;

    uint64_t get_target_blockchain_height() const { return target_height; }
    void set_target_blockchain_height(uint64_t height) { target_height = height; }

    bool have_block(const crypto::hash& hash, int* where = nullptr) const
    {
      if (!known_top || hash != crypto::null_hash)
        return false;
      if (where)
        *where = HAVE_BLOCK_MAIN_CHAIN;
      return true;
    }

    mutable size_t complement_calls = 0;
    std::vector<crypto::hash> complement_hashes;
    std::vector<crypto::hash> pool_hashes;
    std::map<crypto::hash, std::pair<cryptonote::blobdata, cryptonote::relay_method>> pool_txs;

    bool get_txpool_complement(const std::vector<crypto::hash>&, std::vector<crypto::hash>& hashes) const
    {
      ++complement_calls;
      hashes = complement_hashes;
      return true;
    }

    bool get_pool_transaction_hashes(std::vector<crypto::hash>& hashes, bool = true) const
    {
      hashes = pool_hashes;
      return true;
    }

    bool pool_has_tx(const crypto::hash& hash,
        cryptonote::relay_category category = cryptonote::relay_category::legacy) const
    {
      const auto it = pool_txs.find(hash);
      return it != pool_txs.end() && cryptonote::matches_category(it->second.second, category);
    }

    cryptonote::blockchain_storage& get_blockchain_storage() { return storage; }
    bool handle_incoming_tx(const cryptonote::blobdata&, cryptonote::transaction&, crypto::hash&,
        cryptonote::tx_verification_context& tvc, cryptonote::relay_method method, bool relayed)
    {
      const size_t index = handled_txs++;
      incoming_method = method;
      incoming_relayed = relayed;
      if (index >= tx_results.size() || !tx_results[index])
        return false;
      tvc.m_relay = method == cryptonote::relay_method::forward ? cryptonote::relay_method::none : method;
      return true;
    }
  };

  struct tx_relay_test_endpoint : nodetool::p2p_endpoint_stub<cryptonote::cryptonote_connection_context>
  {
    using context_type = cryptonote::cryptonote_connection_context;
    struct notification
    {
      int command;
      boost::uuids::uuid peer;
      std::string payload;

      template<class Command>
      typename Command::request get() const
      {
        typename Command::request request{};
        EXPECT_EQ(command, int{Command::ID});
        EXPECT_TRUE(epee::serialization::load_t_from_binary(request,
            epee::strspan<uint8_t>(payload), &default_levin_limits));
        return request;
      }
    };
    struct relay
    {
      std::vector<cryptonote::blobdata> txs;
      std::vector<crypto::hash> hashes;
      epee::net_utils::zone origin;
      boost::uuids::uuid source;
      cryptonote::relay_method method;
    };
    std::vector<notification> notifications;
    std::vector<relay> relays;
    std::vector<std::pair<context_type*, uint32_t>> connections;
    std::vector<boost::uuids::uuid> callbacks;
    size_t dropped = 0;

    epee::net_utils::zone send_txs(std::vector<cryptonote::blobdata> txs,
        std::vector<crypto::hash>&& hashes, epee::net_utils::zone origin,
        const boost::uuids::uuid& source, cryptonote::relay_method method) override
    {
      relays.push_back({std::move(txs), std::move(hashes), origin, source, method});
      return origin;
    }

    bool invoke_notify_to_peer(int command, epee::levin::message_writer message,
        const epee::net_utils::connection_context_base& context) override
    {
      const auto bytes = message.finalize_notify(command);
      const auto offset = sizeof(epee::levin::bucket_head2);
      notifications.push_back({command, context.m_connection_id,
          std::string(reinterpret_cast<const char*>(bytes.data()) + offset, bytes.size() - offset)});
      return true;
    }

    bool drop_connection(const epee::net_utils::connection_context_base&) override
    {
      ++dropped;
      return true;
    }

    void request_callback(const epee::net_utils::connection_context_base& context) override
    {
      callbacks.push_back(context.m_connection_id);
    }

    void for_each_connection(std::function<bool(context_type&, nodetool::peerid_type, uint32_t)> callback) override
    {
      for (const auto& connection : connections)
        if (!callback(*connection.first, 0, connection.second))
          break;
    }

    bool for_connection(const boost::uuids::uuid& id,
        std::function<bool(context_type&, nodetool::peerid_type, uint32_t)> callback) override
    {
      for (const auto& connection : connections)
        if (connection.first->m_connection_id == id)
          return callback(*connection.first, 0, connection.second);
      return false;
    }
  };

  class tx_relay_protocol_test : public testing::Test
  {
  protected:
    using context_type = cryptonote::cryptonote_connection_context;
    tx_relay_test_core core;
    tx_relay_test_endpoint endpoint;
    cryptonote::t_cryptonote_protocol_handler<tx_relay_test_core> protocol{core, &endpoint, true};
    context_type context;
    context_type other_context;

    tx_relay_protocol_test()
    {
      boost::uuids::uuid peer{};
      boost::uuids::uuid other_peer{};
      *peer.begin() = 1;
      *other_peer.begin() = 2;
      static_cast<epee::net_utils::connection_context_base&>(context) =
          epee::net_utils::connection_context_base{peer, MAKE_IPV4_ADDRESS(192, 0, 2, 1), false, false};
      static_cast<epee::net_utils::connection_context_base&>(other_context) =
          epee::net_utils::connection_context_base{other_peer, MAKE_IPV4_ADDRESS(192, 0, 2, 2), false, false};
      context.set_state_normal();
      other_context.set_state_normal();
      endpoint.connections = {{&context, P2P_SUPPORT_FLAGS}, {&other_context, P2P_SUPPORT_FLAGS}};
    }

    template<class Command>
    int notify(typename Command::request& request, context_type& peer)
    {
      epee::byte_slice payload;
      EXPECT_TRUE(epee::serialization::store_t_to_binary(request, payload));
      epee::byte_stream output;
      bool handled = false;
      const int result = protocol.handle_invoke_map(true, Command::ID,
          {payload.data(), payload.size()}, output, peer, handled);
      EXPECT_TRUE(handled);
      return result;
    }

    void drain_callbacks()
    {
      std::vector<boost::uuids::uuid> callbacks;
      callbacks.swap(endpoint.callbacks);
      for (const auto& peer : callbacks)
      {
        const auto connection = std::find_if(endpoint.connections.begin(), endpoint.connections.end(),
            [&peer](const std::pair<context_type*, uint32_t>& entry) { return entry.first->m_connection_id == peer; });
        ASSERT_NE(connection, endpoint.connections.end());
        EXPECT_TRUE(protocol.on_callback(*connection->first));
      }
    }
  };

  class tx_relay_partial_response_test : public tx_relay_protocol_test,
      public testing::WithParamInterface<cryptonote::relay_method>
  {
  protected:
    void check_partial_response(const cryptonote::blobdata& rejected_blob, size_t expected_handled)
    {
      const cryptonote::transaction accepted_tx{};
      const auto accepted_blob = cryptonote::tx_to_blob(accepted_tx);
      const auto accepted_hash = cryptonote::get_transaction_hash(accepted_tx);
      const crypto::hash omitted_hash{1};
      core.tx_results = {true, false};

      cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
      inventory.t = {accepted_hash, omitted_hash};
      ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
      ASSERT_EQ(endpoint.notifications.size(), 1u);
      const auto requested = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();
      ASSERT_EQ(requested.t, inventory.t);

      inventory.t = {omitted_hash};
      ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, other_context), 1);
      ASSERT_EQ(endpoint.notifications.size(), 1u);

      cryptonote::NOTIFY_NEW_TRANSACTIONS::request response{};
      response.nonce = requested.n;
      response.dandelionpp_fluff = GetParam() == cryptonote::relay_method::fluff;
      response.txs = {accepted_blob, rejected_blob};
      EXPECT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(response, context), LEVIN_ERROR_CONNECTION);
      EXPECT_EQ(core.handled_txs, expected_handled);
      EXPECT_EQ(endpoint.dropped, 1u);

      ASSERT_EQ(endpoint.relays.size(), 1u);
      const auto& relayed = endpoint.relays.front();
      EXPECT_EQ(relayed.txs, std::vector<cryptonote::blobdata>{accepted_blob});
      EXPECT_EQ(relayed.hashes, std::vector<crypto::hash>{accepted_hash});
      EXPECT_EQ(relayed.origin, epee::net_utils::zone::public_);
      EXPECT_EQ(relayed.source, context.m_connection_id);
      EXPECT_EQ(relayed.method, GetParam());

      // Retry before on_connection_close releases the peer's requests.
      ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, other_context), 1);
      ASSERT_EQ(endpoint.notifications.size(), 2u);
      EXPECT_EQ(endpoint.notifications.back().peer, other_context.m_connection_id);
      EXPECT_EQ(endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>().t, inventory.t);
    }
  };
}

TEST_F(tx_relay_protocol_test, transaction_ingress_zone_and_direction)
{
  using cryptonote::relay_method;
  const epee::net_utils::network_address addresses[] = {
    net::tor_address::unknown(),
    net::i2p_address::unknown(),
    MAKE_IPV4_ADDRESS_PORT(192, 0, 2, 1, 18080)
  };
  core.tx_results = {true};
  cryptonote::NOTIFY_NEW_TRANSACTIONS::request request{};
  request.txs = {cryptonote::tx_to_blob(cryptonote::transaction{})};

  for (const auto& address : addresses)
  {
    const bool is_public = address.get_zone() == epee::net_utils::zone::public_;
    for (const bool incoming : {false, true})
    {
      static_cast<epee::net_utils::connection_context_base&>(context) =
          epee::net_utils::connection_context_base{context.m_connection_id, address, incoming, false};
      for (const bool fluff : {false, true})
      {
        SCOPED_TRACE(::testing::Message() << address.str() << ", incoming=" << incoming << ", fluff=" << fluff);
        core.handled_txs = 0;
        endpoint.relays.clear();
        request.dandelionpp_fluff = fluff;
        ASSERT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(request, context), 1);
        ASSERT_EQ(endpoint.dropped, 0u);
        ASSERT_EQ(endpoint.relays.size(), is_public ? 1u : 0u);
        if (!is_public && !incoming)
        {
          EXPECT_EQ(core.handled_txs, 0u);
          continue;
        }

        ASSERT_EQ(core.handled_txs, 1u);
        EXPECT_TRUE(core.incoming_relayed);
        if (is_public)
        {
          EXPECT_EQ(core.incoming_method, fluff ? relay_method::fluff : relay_method::stem);
          EXPECT_EQ(endpoint.relays.front().method, core.incoming_method);
        }
        else
          EXPECT_EQ(core.incoming_method, relay_method::forward);
      }
    }
  }
}

TEST_F(tx_relay_protocol_test, rejects_transaction_before_parsing_next_blob)
{
  // Script outputs expand substantially during parsing.
  cryptonote::transaction tx;
  tx.vout.resize(1024, cryptonote::tx_out{0, cryptonote::txout_to_script{}});
  cryptonote::blobdata blob;
  ASSERT_TRUE(cryptonote::tx_to_blob(tx, blob));

  cryptonote::NOTIFY_NEW_TRANSACTIONS::request response{};
  response.txs = {blob, "invalid transaction"};
  EXPECT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(response, context), LEVIN_ERROR_CONNECTION);
  EXPECT_EQ(core.handled_txs, 1);
  EXPECT_EQ(endpoint.dropped, 1);
}

TEST_F(tx_relay_protocol_test, duplicate_transactions_rejected_before_admission)
{
  const auto blob = cryptonote::tx_to_blob(cryptonote::transaction{});
  cryptonote::NOTIFY_NEW_TRANSACTIONS::request response{};
  response.txs = {blob, blob};
  EXPECT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(response, context), LEVIN_ERROR_CONNECTION);
  EXPECT_EQ(core.handled_txs, 0);
  EXPECT_EQ(endpoint.dropped, 1);
}

TEST_F(tx_relay_protocol_test, failed_response_releases_processing_requests)
{
  cryptonote::NOTIFY_TX_POOL_HASH::request hashes{};
  hashes.t = {crypto::hash{1}};
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(hashes, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 1);
  const auto requested = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();

  cryptonote::NOTIFY_NEW_TRANSACTIONS::request response{};
  response.nonce = requested.n;
  response.txs = {"invalid transaction"};
  EXPECT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(response, context), LEVIN_ERROR_CONNECTION);
  EXPECT_EQ(endpoint.dropped, 1);

  // Release requests before the endpoint delivers on_connection_close.
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(hashes, other_context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 2);
  EXPECT_EQ(endpoint.notifications.back().peer, other_context.m_connection_id);
  EXPECT_EQ(endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>().t, hashes.t);
}

TEST_P(tx_relay_partial_response_test, relays_accepted_prefix_on_parse_failure)
{
  check_partial_response("invalid transaction", 1);
}

TEST_P(tx_relay_partial_response_test, relays_accepted_prefix_on_verification_failure)
{
  cryptonote::transaction rejected_tx{};
  rejected_tx.extra = {1};
  check_partial_response(cryptonote::tx_to_blob(rejected_tx), 2);
}

INSTANTIATE_TEST_SUITE_P(stem_and_fluff, tx_relay_partial_response_test,
    testing::Values(cryptonote::relay_method::stem, cryptonote::relay_method::fluff));

TEST(node_server, peer_group)
{
  using nodetool::get_peer_group;
  const auto ipv4 = get_peer_group(MAKE_IPV4_ADDRESS(192, 0, 2, 1));
  const auto next_ipv4 = get_peer_group(MAKE_IPV4_ADDRESS(192, 0, 3, 1));
  ASSERT_TRUE(ipv4);
  ASSERT_TRUE(next_ipv4);
  EXPECT_TRUE(ipv4 == get_peer_group(MAKE_IPV4_ADDRESS(192, 0, 2, 254)));
  EXPECT_TRUE(ipv4 == get_peer_group(make_ipv6("::ffff:192.0.2.254")));
  EXPECT_FALSE(ipv4 == next_ipv4);

  const auto ipv6 = get_peer_group(make_ipv6("2001:db8:1::1"));
  const auto next_ipv6 = get_peer_group(make_ipv6("2001:db9::1"));
  ASSERT_TRUE(ipv6);
  ASSERT_TRUE(next_ipv6);
  EXPECT_TRUE(ipv6 == get_peer_group(make_ipv6("2001:db8:ffff::1")));
  EXPECT_FALSE(ipv6 == next_ipv6);

  // Peer selection also groups unique-local IPv6 addresses by /32.
  const auto local = get_peer_group(make_ipv6("fd00:1:2::1"));
  ASSERT_TRUE(local);
  EXPECT_TRUE(local == get_peer_group(make_ipv6("fd00:1:3::2")));

  // The IPv4 subnet and IPv6 prefix both begin with c0 00 02 00.
  const auto ipv6_same_bytes = get_peer_group(make_ipv6("c000:200::1"));
  ASSERT_TRUE(ipv6_same_bytes);
  EXPECT_FALSE(ipv4 == ipv6_same_bytes);
  EXPECT_FALSE(get_peer_group(net::tor_address::unknown()));
  EXPECT_FALSE(get_peer_group(net::i2p_address::unknown()));
}

TEST(node_server, ipv6_local_address)
{
  const auto make_ipv6 = [](const char* ip) {
    return epee::net_utils::network_address{
      epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6(ip), 18080}
    };
  };

  EXPECT_TRUE(make_ipv6("fe80::1").is_local());
  EXPECT_TRUE(make_ipv6("fec0::1").is_local());
  EXPECT_TRUE(make_ipv6("fc00::1").is_local());
  EXPECT_TRUE(make_ipv6("fd12:3456:789a::1").is_local());
  EXPECT_FALSE(make_ipv6("fe00::1").is_local());
  EXPECT_FALSE(make_ipv6("fb00::1").is_local());
  EXPECT_FALSE(make_ipv6("2001:db8::1").is_local());
  EXPECT_FALSE(make_ipv6("::1").is_local());
}

static bool is_blocked(Server &server, const epee::net_utils::network_address &address, time_t *t = NULL)
{
  std::map<std::string, time_t> hosts = server.get_blocked_hosts();
  for (auto rec: hosts)
  {
    if (rec.first == address.host_str())
    {
      if (t)
        *t = rec.second;
      return true;
    }
  }

  if (address.get_type_id() == epee::net_utils::address_type::ipv4)
  {
    const epee::net_utils::ipv4_network_address ipv4_address = address.as<epee::net_utils::ipv4_network_address>();

    const std::map<epee::net_utils::ipv4_network_subnet, time_t> subnets = server.get_blocked_subnets();
    for (const auto &subnet : subnets)
      if (subnet.first.matches(ipv4_address))
        return true;
  }
  else if (address.get_type_id() == epee::net_utils::address_type::ipv6)
  {
    const epee::net_utils::ipv6_network_address ipv6_address = address.as<epee::net_utils::ipv6_network_address>();

    const std::map<epee::net_utils::ipv6_network_subnet, time_t> subnets = server.get_blocked_ipv6_subnets();
    for (const auto &subnet : subnets)
      if (subnet.first.matches(ipv6_address))
        return true;
  }

  return false;
}

TEST(node_server, ipv4_mapped_ipv6_address)
{
  boost::asio::ip::address_v6::bytes_type bytes = {};
  bytes[10] = 0xff;
  bytes[11] = 0xff;
  bytes[12] = 45;
  bytes[13] = 155;
  bytes[14] = 69;
  bytes[15] = 10;

  const epee::net_utils::network_address mapped{
    epee::net_utils::ipv6_network_address{boost::asio::ip::address_v6{bytes}, 18080}
  };
  const std::optional<epee::net_utils::ipv4_network_address> ipv4 = epee::net_utils::get_ipv4_mapped_address(mapped);
  ASSERT_TRUE(bool(ipv4));
  EXPECT_EQ("45.155.69.10", ipv4->host_str());
  EXPECT_EQ(18080, ipv4->port());

  const epee::net_utils::network_address ipv6{
    epee::net_utils::ipv6_network_address{boost::asio::ip::address_v6::loopback(), 18080}
  };
  EXPECT_FALSE(epee::net_utils::get_ipv4_mapped_address(ipv6));

  EXPECT_TRUE(nodetool::is_forbidden_ipv6_address(mapped));
  EXPECT_FALSE(nodetool::is_forbidden_ipv6_address(ipv6));
  EXPECT_TRUE(nodetool::should_skip_connect_address(mapped, true));
  EXPECT_TRUE(nodetool::should_skip_connect_address(ipv6, false));
  EXPECT_FALSE(nodetool::should_skip_connect_address(ipv6, true));
}

TEST(node_server, unspecified_ipv6_address)
{
  const epee::net_utils::network_address unspecified{
    epee::net_utils::ipv6_network_address{boost::asio::ip::address_v6::any(), 18080}
  };
  EXPECT_TRUE(nodetool::is_forbidden_ipv6_address(unspecified));
  EXPECT_TRUE(nodetool::should_skip_connect_address(unspecified, true));
  EXPECT_TRUE(nodetool::should_skip_connect_address(unspecified, false));

  const epee::net_utils::network_address ipv6{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("2001:db8::1"), 18080}
  };
  EXPECT_FALSE(nodetool::is_forbidden_ipv6_address(ipv6));
  EXPECT_FALSE(nodetool::should_skip_connect_address(ipv6, true));
  EXPECT_TRUE(nodetool::should_skip_connect_address(ipv6, false));
}

TEST(node_server, p2p_connection_limit_ipv6_by_64)
{
  const epee::net_utils::network_address ipv6_a{
    epee::net_utils::ipv6_network_address{
      boost::asio::ip::make_address_v6("2001:db8:abcd:1234:1111:2222:3333:4444"), 18080
    }
  };
  const epee::net_utils::network_address ipv6_b{
    epee::net_utils::ipv6_network_address{
      boost::asio::ip::make_address_v6("2001:db8:abcd:1234:ffff:eeee:dddd:cccc"), 18080
    }
  };
  const epee::net_utils::network_address ipv6_c{
    epee::net_utils::ipv6_network_address{
      boost::asio::ip::make_address_v6("2001:db8:abcd:1235::1"), 18080
    }
  };

  EXPECT_TRUE(nodetool::is_same_p2p_connection_limit_host(ipv6_a, ipv6_b));
  EXPECT_FALSE(nodetool::is_same_p2p_connection_limit_host(ipv6_a, ipv6_c));

  const epee::net_utils::network_address loopback_a{
    epee::net_utils::ipv6_network_address{boost::asio::ip::address_v6::loopback(), 18080}
  };
  const epee::net_utils::network_address loopback_b{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("::2"), 18080}
  };
  EXPECT_FALSE(nodetool::is_same_p2p_connection_limit_host(loopback_a, loopback_b));

  const epee::net_utils::network_address link_local_a{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("fe80::1"), 18080}
  };
  const epee::net_utils::network_address link_local_b{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("fe80::2"), 18080}
  };
  EXPECT_FALSE(nodetool::is_same_p2p_connection_limit_host(link_local_a, link_local_b));

  const epee::net_utils::network_address unique_local_a{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("fc00::1"), 18080}
  };
  const epee::net_utils::network_address unique_local_b{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("fc00::2"), 18080}
  };
  EXPECT_FALSE(nodetool::is_same_p2p_connection_limit_host(unique_local_a, unique_local_b));

  const epee::net_utils::network_address unique_local_c{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("fd00::1"), 18080}
  };
  const epee::net_utils::network_address unique_local_d{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("fd00::2"), 18080}
  };
  EXPECT_FALSE(nodetool::is_same_p2p_connection_limit_host(unique_local_c, unique_local_d));

  const epee::net_utils::network_address multicast_a{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("ff00::1"), 18080}
  };
  const epee::net_utils::network_address multicast_b{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("ff00::2"), 18080}
  };
  EXPECT_FALSE(nodetool::is_same_p2p_connection_limit_host(multicast_a, multicast_b));

  const epee::net_utils::network_address site_local_a{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("fec0::1"), 18080}
  };
  const epee::net_utils::network_address site_local_b{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("fec0::2"), 18080}
  };
  EXPECT_FALSE(nodetool::is_same_p2p_connection_limit_host(site_local_a, site_local_b));

  const epee::net_utils::network_address ipv4_a{MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 1, 18080)};
  const epee::net_utils::network_address ipv4_b{MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 2, 18080)};
  EXPECT_FALSE(nodetool::is_same_p2p_connection_limit_host(ipv4_a, ipv4_b));

  boost::asio::ip::address_v6::bytes_type bytes_a = {};
  bytes_a[10] = 0xff;
  bytes_a[11] = 0xff;
  bytes_a[12] = 203;
  bytes_a[13] = 0;
  bytes_a[14] = 113;
  bytes_a[15] = 1;
  const epee::net_utils::network_address mapped_a{
    epee::net_utils::ipv6_network_address{boost::asio::ip::address_v6{bytes_a}, 18080}
  };

  boost::asio::ip::address_v6::bytes_type bytes_b = bytes_a;
  bytes_b[15] = 2;
  const epee::net_utils::network_address mapped_b{
    epee::net_utils::ipv6_network_address{boost::asio::ip::address_v6{bytes_b}, 18080}
  };
  EXPECT_FALSE(nodetool::is_same_p2p_connection_limit_host(mapped_a, mapped_b));
}

TEST(node_server, pending_pingbacks_per_host)
{
  nodetool::pending_pingbacks tracker;
  const epee::net_utils::network_address host{MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 1, 18080)};
  const epee::net_utils::network_address other_port{MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 1, 28080)};
  auto slot = tracker.reserve(host);
  ASSERT_TRUE(slot);
  EXPECT_FALSE(tracker.reserve(other_port));
  EXPECT_FALSE(tracker.reserve(make_ipv6("::ffff:203.0.113.1")));

  auto retained = slot;
  slot.reset();
  EXPECT_FALSE(tracker.reserve(host));
  retained->release();
  slot = tracker.reserve(other_port);
  ASSERT_TRUE(slot);
  retained->release();
  retained.reset();
  EXPECT_FALSE(tracker.reserve(host));
  slot.reset();
  EXPECT_TRUE(tracker.reserve(host));

  slot = tracker.reserve(make_ipv6("2001:db8:1:2::1"));
  ASSERT_TRUE(slot);
  EXPECT_FALSE(tracker.reserve(make_ipv6("2001:db8:1:2::2")));
  EXPECT_TRUE(tracker.reserve(make_ipv6("2001:db8:1:3::1")));
}

TEST(node_server, pending_pingbacks_per_group)
{
  using epee::net_utils::network_address;
  const auto check_limit = [](const std::array<network_address, 5>& group, const network_address& other_group) {
    SCOPED_TRACE(other_group.host_str());
    nodetool::pending_pingbacks tracker;
    std::array<decltype(tracker.reserve(other_group)), 4> slots;
    for (size_t i = 0; i < slots.size(); ++i)
    {
      slots[i] = tracker.reserve(group[i]);
      ASSERT_TRUE(slots[i]);
    }
    EXPECT_FALSE(tracker.reserve(group.back()));
    EXPECT_TRUE(tracker.reserve(other_group));
    slots.front()->release();
    EXPECT_TRUE(tracker.reserve(group.back()));
  };

  check_limit({MAKE_IPV4_ADDRESS(192, 0, 2, 1), MAKE_IPV4_ADDRESS(192, 0, 2, 2),
    MAKE_IPV4_ADDRESS(192, 0, 2, 3), make_ipv6("::ffff:192.0.2.4"), MAKE_IPV4_ADDRESS(192, 0, 2, 5)},
    MAKE_IPV4_ADDRESS(192, 0, 3, 1));
  check_limit({make_ipv6("2001:db8:1::1"), make_ipv6("2001:db8:2::1"), make_ipv6("2001:db8:3::1"),
    make_ipv6("2001:db8:4::1"), make_ipv6("2001:db8:5::1")}, make_ipv6("2001:db9::1"));
}

TEST(node_server, pending_pingbacks_total_limit)
{
  nodetool::pending_pingbacks tracker;
  const epee::net_utils::network_address extra_host{MAKE_IPV4_ADDRESS(192, 0, 2, 1)};
  std::array<decltype(tracker.reserve(extra_host)), 64> slots;
  for (unsigned i = 0; i < slots.size(); ++i)
  {
    slots[i] = tracker.reserve(MAKE_IPV4_ADDRESS(203, 0, i, 1));
    ASSERT_TRUE(slots[i]);
  }
  EXPECT_FALSE(tracker.reserve(extra_host));
  slots.back().reset();
  EXPECT_TRUE(tracker.reserve(extra_host));
}

TEST(node_server, pending_pingbacks_shutdown)
{
  const auto reserve_and_stop = [] {
    nodetool::pending_pingbacks tracker;
    auto slot = tracker.reserve(MAKE_IPV4_ADDRESS(203, 0, 113, 1));
    tracker.stop();
    EXPECT_FALSE(tracker.reserve(MAKE_IPV4_ADDRESS(203, 0, 113, 2)));
    return slot;
  };

  auto slot = reserve_and_stop();
  ASSERT_TRUE(slot);
  slot->release();
}

namespace
{
  using path_t = boost::filesystem::path;
  using ec_t = boost::system::error_code;

  path_t create_temp_dir(const char* pattern)
  {
    ec_t ec;
    path_t path = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path(pattern, ec);
    if (ec)
      return path_t{};

    const bool success = boost::filesystem::create_directory(path, ec);
    if (!ec && success)
      return path;

    return path_t{};
  }

  void remove_tree(const path_t& path)
  {
    ec_t ec;
    boost::filesystem::remove_all(path, ec);
  }

  boost::program_options::variables_map make_regtest_options(const path_t& dir)
  {
    boost::program_options::options_description desc;
    cryptonote::core::init_options(desc);
    Server::init_options(desc);

    std::vector<std::string> args{
      "--regtest",
      "--p2p-bind-ip=127.0.0.1",
      "--out-peers=0",
      "--in-peers=0",
      "--data-dir",
      dir.string(),
      "--check-updates=disabled",
      "--disable-dns-checkpoints",
      "--offline",
    };

    boost::program_options::variables_map vm;
    boost::program_options::store(
      boost::program_options::command_line_parser(args).options(desc).run(),
      vm
    );
    boost::program_options::notify(vm);
    return vm;
  }

  nodetool::peerlist_entry make_peer(const epee::net_utils::network_address& address, const nodetool::peerid_type id, const int64_t last_seen)
  {
    nodetool::peerlist_entry peer = AUTO_VAL_INIT(peer);
    peer.adr = address;
    peer.id = id;
    peer.last_seen = last_seen;
    return peer;
  }
}

TEST(node_server, peerlist_merge_rejects_forbidden_ipv6_addresses)
{
  boost::asio::ip::address_v6::bytes_type bytes = {};
  bytes[10] = 0xff;
  bytes[11] = 0xff;
  bytes[12] = 45;
  bytes[13] = 155;
  bytes[14] = 69;
  bytes[15] = 10;

  const epee::net_utils::network_address mapped{
    epee::net_utils::ipv6_network_address{boost::asio::ip::address_v6{bytes}, 18080}
  };
  const epee::net_utils::network_address ipv4{MAKE_IPV4_ADDRESS_PORT(11, 22, 33, 44, 18080)};
  const epee::net_utils::network_address unspecified{
    epee::net_utils::ipv6_network_address{boost::asio::ip::address_v6::any(), 18080}
  };
  const epee::net_utils::network_address ipv6{
    epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6("2001:db8::1"), 18080}
  };

  std::vector<nodetool::peerlist_entry> remote_peerlist;
  remote_peerlist.push_back(make_peer(mapped, 1, 100));
  remote_peerlist.push_back(make_peer(ipv4, 2, 200));
  remote_peerlist.push_back(make_peer(unspecified, 3, 300));
  remote_peerlist.push_back(make_peer(ipv6, 4, 400));

  nodetool::peerlist_manager peerlist;
  ASSERT_TRUE(peerlist.init(nodetool::peerlist_types{}, false));
  ASSERT_TRUE(peerlist.merge_peerlist(remote_peerlist, [](const nodetool::peerlist_entry& pe) {
    return !nodetool::is_forbidden_ipv6_address(pe.adr);
  }));

  std::vector<nodetool::peerlist_entry> gray;
  std::vector<nodetool::peerlist_entry> white;
  peerlist.get_peerlist(gray, white);
  const auto contains_address = [](const std::vector<nodetool::peerlist_entry>& peers, const epee::net_utils::network_address& address) {
    return std::any_of(peers.begin(), peers.end(), [&address](const nodetool::peerlist_entry& peer) {
      return peer.adr == address;
    });
  };
  EXPECT_TRUE(contains_address(gray, ipv4));
  EXPECT_TRUE(contains_address(gray, ipv6));
  EXPECT_FALSE(contains_address(gray, mapped));
  EXPECT_FALSE(contains_address(white, mapped));
  EXPECT_FALSE(contains_address(gray, unspecified));
  EXPECT_FALSE(contains_address(white, unspecified));
}

TEST(node_server, anonymous_outbound_timed_sync_reply_omits_sync_data)
{
  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  cprotocol.set_p2p_endpoint(&server);
  server.add_zone(epee::net_utils::zone::tor);
  server.add_zone(epee::net_utils::zone::i2p);

  using context_t = nodetool::p2p_connection_context_t<cryptonote::cryptonote_connection_context>;
  using timed_sync = nodetool::COMMAND_TIMED_SYNC_T<cryptonote::CORE_SYNC_DATA>;
  epee::levin::levin_commands_handler<context_t>& handler = server;
  const auto reply_height = [&handler](const epee::net_utils::network_address& address, bool inbound) {
    context_t context;
    static_cast<epee::net_utils::connection_context_base&>(context) =
      epee::net_utils::connection_context_base{boost::uuids::uuid{}, address, inbound, false};
    context.set_state_normal();
    const timed_sync::request request{};
    const epee::byte_slice in = epee::serialization::store_t_to_binary(request);
    epee::byte_stream out;
    EXPECT_EQ(handler.invoke(timed_sync::ID, {in.data(), in.size()}, out, context), 1);
    timed_sync::response response{};
    EXPECT_TRUE(epee::serialization::load_t_from_binary(response, {out.data(), out.size()}));
    return response.payload_data.current_height;
  };

  EXPECT_EQ(reply_height(MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 1, 18080), false), 1u);
  EXPECT_EQ(reply_height(net::tor_address::unknown(), true), 1u);
  EXPECT_EQ(reply_height(net::tor_address::unknown(), false), 0u);
  EXPECT_EQ(reply_height(net::i2p_address::unknown(), false), 0u);
}

TEST(node_server, anonymous_outbound_handshake_omits_sync_data)
{
  const path_t dir = create_temp_dir("handshake-%%%%%%%%%%%%%%%%");
  ASSERT_FALSE(dir.empty());
  const epee::scope_guard cleanup([&dir]{ remove_tree(dir); });

  boost::asio::io_context io;
  boost::asio::ip::tcp::acceptor onion_peer{io, {boost::asio::ip::address_v4::loopback(), 0}};
  const std::string onion_address = "vww6ybal4bd7szmgncyruucpgfkqahzddi37ktceo3ah7ngmcopnpyyd.onion:" + std::to_string(onion_peer.local_endpoint().port());

  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  cprotocol.set_p2p_endpoint(&server);

  auto vm = make_regtest_options(dir);
  vm.find(cryptonote::arg_offline.name)->second = boost::program_options::variable_value(false, false);
  vm.find(nodetool::arg_p2p_bind_port.name)->second = boost::program_options::variable_value(std::string("0"), false);
  vm.find(nodetool::arg_tx_proxy.name)->second = boost::program_options::variable_value(std::vector<std::string>{"tor,127.0.0.1:9050"}, false);
  vm.find(nodetool::arg_p2p_add_exclusive_node.name)->second = boost::program_options::variable_value(std::vector<std::string>{onion_address}, false);
  ASSERT_TRUE(server.init(vm));

  using context_t = nodetool::p2p_connection_context_t<cryptonote::cryptonote_connection_context>;
  server.add_zone(epee::net_utils::zone::tor).m_connect = [](auto& zone, const auto& remote, auto ssl) -> boost::optional<context_t> {
    boost::asio::ip::tcp::socket socket{zone.m_net_server.get_io_context()};
    ec_t ec;
    socket.connect({boost::asio::ip::address_v4::loopback(), remote.port()}, ec);
    context_t context{};
    if (ec || !zone.m_net_server.add_connection(context, std::move(socket), remote, ssl))
      return boost::none;
    return {std::move(context)};
  };
  std::thread worker{[&server]{ server.run(); }};

  boost::asio::ip::tcp::socket socket{io};
  epee::levin::bucket_head2 head{};
  std::string body;
  onion_peer.async_accept(socket, [&](const ec_t&) {
    boost::asio::async_read(socket, boost::asio::buffer(&head, sizeof(head)), [&](const ec_t&, std::size_t) {
      body.resize(SWAP64LE(head.m_cb));
      boost::asio::async_read(socket, boost::asio::buffer(body), [](const ec_t&, std::size_t) {});
    });
  });
  io.run_for(std::chrono::seconds{30});
  server.send_stop_signal();
  worker.join();
  server.deinit();

  using handshake = nodetool::COMMAND_HANDSHAKE_T<cryptonote::CORE_SYNC_DATA>;
  ASSERT_EQ(SWAP32LE(head.m_command), uint32_t(handshake::ID));
  handshake::request request{};
  ASSERT_TRUE(epee::serialization::load_t_from_binary(request, body));
  EXPECT_EQ(request.payload_data.current_height, 0u);
}

TEST(node_server, rejects_zero_peer_id_in_inbound_handshake)
{
  const path_t dir = create_temp_dir("zero-peer-id-%%%%%%%%%%%%%%%%");
  ASSERT_FALSE(dir.empty());
  const epee::scope_guard cleanup([&dir]{ remove_tree(dir); });

  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  cprotocol.set_p2p_endpoint(&server);
  ASSERT_TRUE(server.init(make_regtest_options(dir)));

  using context_t = nodetool::p2p_connection_context_t<cryptonote::cryptonote_connection_context>;
  using handshake = nodetool::COMMAND_HANDSHAKE_T<cryptonote::CORE_SYNC_DATA>;
  context_t context;
  static_cast<epee::net_utils::connection_context_base&>(context) =
    epee::net_utils::connection_context_base{boost::uuids::uuid{}, MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 1, 18080), true, false};
  handshake::request request{};
  request.node_data.network_id = ::config::NETWORK_ID;
  request.payload_data.top_id.data[0] = 1;
  request.payload_data.current_height = 1;
  const epee::byte_slice in = epee::serialization::store_t_to_binary(request);
  epee::byte_stream out;
  epee::levin::levin_commands_handler<context_t>& handler = server;
  EXPECT_EQ(handler.invoke(handshake::ID, {in.data(), in.size()}, out, context), 1);
  EXPECT_EQ(context.peer_id, 0u);
  EXPECT_EQ(context.m_state, cryptonote::cryptonote_connection_context::state_before_handshake);

  context_t valid_context;
  static_cast<epee::net_utils::connection_context_base&>(valid_context) =
    epee::net_utils::connection_context_base{boost::uuids::uuid{}, MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 2, 18080), true, false};
  request.node_data.peer_id = 42;
  const epee::byte_slice valid_in = epee::serialization::store_t_to_binary(request);
  epee::byte_stream valid_out;
  EXPECT_EQ(handler.invoke(handshake::ID, {valid_in.data(), valid_in.size()}, valid_out, valid_context), 1);
  EXPECT_EQ(valid_context.peer_id, 42u);
  EXPECT_NE(valid_context.m_state, cryptonote::cryptonote_connection_context::state_before_handshake);
  handshake::response response{};
  ASSERT_TRUE(epee::serialization::load_t_from_binary(response, {valid_out.data(), valid_out.size()}));
  EXPECT_NE(response.node_data.peer_id, 0u);
  EXPECT_TRUE(server.deinit());
}

TEST(node_server, rejects_zero_peer_id_in_outbound_handshake)
{
  const auto try_handshake = [](nodetool::peerid_type peer_id) {
    const path_t dir = create_temp_dir("outbound-peer-id-%%%%%%%%%%%%%%%%");
    if (dir.empty())
      return std::pair<bool, bool>{false, false};
    const epee::scope_guard cleanup([&dir]{ remove_tree(dir); });

    boost::asio::io_context io;
    boost::asio::ip::tcp::acceptor peer{io, {boost::asio::ip::address_v4::loopback(), 0}};
    test_core pr_core;
    cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
    Server server(cprotocol);
    cprotocol.set_p2p_endpoint(&server);
    auto vm = make_regtest_options(dir);
    vm.find(cryptonote::arg_offline.name)->second = boost::program_options::variable_value(false, false);
    vm.find(nodetool::arg_out_peers.name)->second = boost::program_options::variable_value(int64_t(1), false);
    vm.find(nodetool::arg_p2p_allow_local_ip.name)->second = boost::program_options::variable_value(true, false);
    vm.find(nodetool::arg_p2p_bind_port.name)->second = boost::program_options::variable_value(std::string("0"), false);
    vm.find(nodetool::arg_p2p_add_exclusive_node.name)->second = boost::program_options::variable_value(
      std::vector<std::string>{"127.0.0.1:" + std::to_string(peer.local_endpoint().port())}, false);
    if (!server.init(vm))
      return std::pair<bool, bool>{false, false};

    using handshake = nodetool::COMMAND_HANDSHAKE_T<cryptonote::CORE_SYNC_DATA>;
    boost::asio::ip::tcp::socket socket{io};
    epee::levin::bucket_head2 head{};
    std::string body;
    epee::byte_slice reply;
    bool sent = false;
    bool connected_at_reply = false;
    peer.async_accept(socket, [&](const ec_t& ec) {
      if (ec)
        return;
      boost::asio::async_read(socket, boost::asio::buffer(&head, sizeof(head)), [&](const ec_t& ec, std::size_t) {
        if (ec || SWAP32LE(head.m_command) != uint32_t(handshake::ID) || SWAP64LE(head.m_cb) > 1024 * 1024)
          return;
        body.resize(SWAP64LE(head.m_cb));
        boost::asio::async_read(socket, boost::asio::buffer(body), [&](const ec_t& ec, std::size_t) {
          if (ec)
            return;
          handshake::request request{};
          if (!epee::serialization::load_t_from_binary(request, body))
            return;
          connected_at_reply = server.get_public_connections_count() != 0;
          handshake::response response{};
          response.node_data.network_id = ::config::NETWORK_ID;
          response.node_data.peer_id = peer_id;
          response.node_data.support_flags = P2P_SUPPORT_FLAGS;
          response.payload_data.current_height = 1;
          response.payload_data.top_id.data[0] = 1;
          epee::levin::message_writer writer{};
          const epee::byte_slice payload = epee::serialization::store_t_to_binary(response);
          writer.buffer.write({payload.data(), payload.size()});
          reply = writer.finalize_response(handshake::ID, 1);
          boost::asio::async_write(socket, boost::asio::buffer(reply.data(), reply.size()),
            [&](const ec_t& ec, std::size_t) { sent = !ec; });
        });
      });
    });
    std::thread worker{[&server]{ server.run(); }};
    io.run_for(std::chrono::seconds{10});

    bool outcome = false;
    for (unsigned i = 0; sent && i < 200; ++i)
    {
      if (peer_id)
      {
        auto& endpoint = static_cast<nodetool::i_p2p_endpoint<cryptonote::cryptonote_connection_context>&>(server);
        endpoint.for_each_connection([&](auto&, nodetool::peerid_type id, uint32_t) {
          outcome |= id == peer_id;
          return true;
        });
      }
      else
        outcome = server.get_public_connections_count() == 0;
      if (outcome)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    server.send_stop_signal();
    worker.join();
    server.deinit();
    return std::pair<bool, bool>{sent && connected_at_reply, outcome};
  };

  EXPECT_EQ(try_handshake(0), (std::pair<bool, bool>{true, true}));
  EXPECT_EQ(try_handshake(42), (std::pair<bool, bool>{true, true}));
}

TEST(ban, add)
{
  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  cprotocol.set_p2p_endpoint(&server);

  // starts empty
  ASSERT_TRUE(server.get_blocked_hosts().empty());
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,5)));

  // add an IP
  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_TRUE(server.get_blocked_hosts().size() == 1);
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,5)));

  // add the same, should not change
  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_TRUE(server.get_blocked_hosts().size() == 1);
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,5)));

  // remove an unblocked IP, should not change
  ASSERT_FALSE(server.unblock_host(MAKE_IPV4_ADDRESS(1,2,3,5)));
  ASSERT_TRUE(server.get_blocked_hosts().size() == 1);
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,5)));

  // remove the IP, ends up empty
  ASSERT_TRUE(server.unblock_host(MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_TRUE(server.get_blocked_hosts().size() == 0);
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,5)));

  // remove the IP from an empty list, still empty
  ASSERT_FALSE(server.unblock_host(MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_TRUE(server.get_blocked_hosts().size() == 0);
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,5)));

  // add two for known amounts of time, they're both blocked
  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS(1,2,3,4), 1));
  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS(1,2,3,5), 3));
  ASSERT_TRUE(server.get_blocked_hosts().size() == 2);
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,5)));
  ASSERT_TRUE(server.unblock_host(MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_TRUE(server.unblock_host(MAKE_IPV4_ADDRESS(1,2,3,5)));

  // these tests would need to call is_remote_ip_allowed, which is private
#if 0
  // after two seconds, the first IP is unblocked, but not the second yet
  sleep(2);
  ASSERT_TRUE(server.get_blocked_hosts().size() == 1);
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,5)));

  // after two more seconds, the second IP is also unblocked
  sleep(2);
  ASSERT_TRUE(server.get_blocked_hosts().size() == 0);
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,5)));
#endif

  // add an IP again, then re-ban for longer, then shorter
  time_t t;
  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS(1,2,3,4), 2));
  ASSERT_TRUE(server.get_blocked_hosts().size() == 1);
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4), &t));
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,5)));
  ASSERT_TRUE(t >= 1);
  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS(1,2,3,4), 9));
  ASSERT_TRUE(server.get_blocked_hosts().size() == 1);
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4), &t));
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,5)));
  ASSERT_TRUE(t >= 8);
  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS(1,2,3,4), 5));
  ASSERT_TRUE(server.get_blocked_hosts().size() == 1);
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4), &t));
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,5)));
  ASSERT_TRUE(t >= 4);
}

TEST(ban, limit)
{
  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  cprotocol.set_p2p_endpoint(&server);

  // starts empty
  ASSERT_TRUE(server.get_blocked_hosts().empty());
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS(1,2,3,4), std::numeric_limits<time_t>::max() - 1));
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS(1,2,3,4), 1));
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS(1,2,3,4)));

  const auto ipv4_subnet = MAKE_IPV4_SUBNET(192,0,2,0,24);
  const auto ipv6_subnet = make_ipv6_subnet("2001:db8::", 32);
  ASSERT_TRUE(server.block_subnet(ipv4_subnet, std::numeric_limits<time_t>::max()));
  ASSERT_TRUE(server.block_subnet(ipv6_subnet, std::numeric_limits<time_t>::max()));
  ASSERT_TRUE(server.block_subnet(ipv4_subnet, DNS_BLOCKLIST_LIFETIME, true));
  ASSERT_TRUE(server.block_subnet(ipv6_subnet, DNS_BLOCKLIST_LIFETIME, true));
  ASSERT_EQ(std::numeric_limits<time_t>::max(), server.get_blocked_subnets().at(ipv4_subnet));
  ASSERT_EQ(std::numeric_limits<time_t>::max(), server.get_blocked_ipv6_subnets().at(ipv6_subnet));
  ASSERT_TRUE(server.block_subnet(ipv4_subnet, 1));
  ASSERT_TRUE(server.block_subnet(ipv6_subnet, 1));
  ASSERT_LT(server.get_blocked_subnets().at(ipv4_subnet), std::numeric_limits<time_t>::max());
  ASSERT_LT(server.get_blocked_ipv6_subnets().at(ipv6_subnet), std::numeric_limits<time_t>::max());
}

TEST(ban, clear)
{
  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  cprotocol.set_p2p_endpoint(&server);

  ASSERT_FALSE(server.clear_bans());
  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS(1,2,3,4)));
  ASSERT_TRUE(server.block_subnet(MAKE_IPV4_SUBNET(5,6,7,0,24)));
  ASSERT_TRUE(server.block_subnet(make_ipv6_subnet("2001:db8::", 32)));
  ASSERT_TRUE(server.clear_bans());
  ASSERT_TRUE(server.get_blocked_hosts().empty());
  ASSERT_TRUE(server.get_blocked_subnets().empty());
  ASSERT_TRUE(server.get_blocked_ipv6_subnets().empty());
  ASSERT_FALSE(server.clear_bans());
}

TEST(ban, subnet)
{
  time_t seconds;
  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  const auto node_dir = create_temp_dir("ban-subnet-%%%%%%%%%%%%%%%%");
  ASSERT_TRUE(!node_dir.empty());
  const epee::scope_guard auto_remove_node_dir([&node_dir](){
      remove_tree(node_dir);
    });

  const auto vm = make_regtest_options(node_dir);
  ASSERT_TRUE(server.init(vm));
  cprotocol.set_p2p_endpoint(&server);

  ASSERT_TRUE(server.block_subnet(MAKE_IPV4_SUBNET(1,2,3,4,24), 10));
  ASSERT_TRUE(server.get_blocked_subnets().size() == 1);
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(1,2,3,4), &seconds));
  ASSERT_TRUE(seconds >= 9);
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(1,2,3,255), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(1,2,3,0), &seconds));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(1,2,4,0), &seconds));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(1,2,2,0), &seconds));
  ASSERT_TRUE(server.unblock_subnet(MAKE_IPV4_SUBNET(1,2,3,8,24)));
  ASSERT_TRUE(server.get_blocked_subnets().size() == 0);
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(1,2,3,255), &seconds));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(1,2,3,0), &seconds));
  ASSERT_TRUE(server.block_subnet(MAKE_IPV4_SUBNET(1,2,3,4,8), 10));
  ASSERT_TRUE(server.get_blocked_subnets().size() == 1);
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(1,255,3,255), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(1,0,3,255), &seconds));
  ASSERT_TRUE(server.unblock_subnet(MAKE_IPV4_SUBNET(1,2,3,8,24)));
  ASSERT_TRUE(server.get_blocked_subnets().size() == 16);
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(1,2,3,8), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(1,2,2,255), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(1,2,4,0), &seconds));
  ASSERT_TRUE(server.unblock_subnet(MAKE_IPV4_SUBNET(1,255,0,0,8)));
  ASSERT_TRUE(server.get_blocked_subnets().size() == 0);
}

TEST(ban, subnet_arithmetic)
{
  time_t seconds;
  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  const auto node_dir = create_temp_dir("ban-subnet-arithmetic-%%%%%%%%%%%%%%%%");
  ASSERT_TRUE(!node_dir.empty());
  const epee::scope_guard auto_remove_node_dir([&node_dir](){
      remove_tree(node_dir);
    });

  const auto vm = make_regtest_options(node_dir);
  ASSERT_TRUE(server.init(vm));
  cprotocol.set_p2p_endpoint(&server);

  ASSERT_NO_THROW((void)(MAKE_IPV4_SUBNET(0,0,0,0,0)));
  ASSERT_NO_THROW((void)(MAKE_IPV4_SUBNET(203,0,113,9,32)));
  ASSERT_THROW((void)(MAKE_IPV4_SUBNET(203,0,113,9,33)), std::runtime_error);

  ASSERT_TRUE(server.block_subnet(MAKE_IPV4_SUBNET(172,16,0,0,16), 10));
  ASSERT_TRUE(server.block_subnet(MAKE_IPV4_SUBNET(172,16,1,0,24), 10));
  ASSERT_TRUE(server.unblock_subnet(MAKE_IPV4_SUBNET(172,16,0,0,16)));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,16,1,1), &seconds));
  ASSERT_TRUE(server.get_blocked_subnets().empty());

  ASSERT_TRUE(server.block_subnet(MAKE_IPV4_SUBNET(172,16,0,0,12), 10));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,16,1,1), &seconds));
  ASSERT_TRUE(server.unblock_subnet(MAKE_IPV4_SUBNET(172,16,1,0,24)));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,16,1,1), &seconds));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,16,1,255), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,16,0,255), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,16,2,0), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,31,255,255), &seconds));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,15,255,255), &seconds));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,32,0,0), &seconds));
  ASSERT_TRUE(server.get_blocked_subnets().size() == 12);

  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS(172,16,2,42), 10));
  ASSERT_TRUE(server.unblock_subnet(MAKE_IPV4_SUBNET(172,16,2,0,24)));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,16,2,42), &seconds));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,16,2,255), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,16,3,0), &seconds));
  ASSERT_TRUE(server.get_blocked_subnets().size() == 12);

  ASSERT_TRUE(server.unblock_subnet(MAKE_IPV4_SUBNET(172,16,3,7,32)));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,16,3,6), &seconds));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,16,3,7), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(172,16,3,8), &seconds));

  ASSERT_TRUE(server.block_subnet(MAKE_IPV4_SUBNET(203,0,113,9,32), 10));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(203,0,113,9), &seconds));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(203,0,113,8), &seconds));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(203,0,113,10), &seconds));
  ASSERT_TRUE(server.unblock_subnet(MAKE_IPV4_SUBNET(203,0,113,9,32)));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(203,0,113,9), &seconds));

  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS(10,1,2,3), 10));
  ASSERT_TRUE(server.block_subnet(MAKE_IPV4_SUBNET(192,0,2,0,24), 10));
  ASSERT_TRUE(server.unblock_subnet(MAKE_IPV4_SUBNET(0,0,0,0,0)));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(10,1,2,3), &seconds));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(192,0,2,100), &seconds));
  ASSERT_TRUE(server.get_blocked_hosts().empty());
  ASSERT_TRUE(server.get_blocked_subnets().empty());

  ASSERT_TRUE(server.block_subnet(MAKE_IPV4_SUBNET(0,0,0,0,0), 10));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(0,0,0,0), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(255,255,255,255), &seconds));
  ASSERT_TRUE(server.unblock_subnet(MAKE_IPV4_SUBNET(203,0,113,9,32)));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(203,0,113,8), &seconds));
  ASSERT_FALSE(server.is_host_blocked(MAKE_IPV4_ADDRESS(203,0,113,9), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(203,0,113,10), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(0,0,0,0), &seconds));
  ASSERT_TRUE(server.is_host_blocked(MAKE_IPV4_ADDRESS(255,255,255,255), &seconds));
  ASSERT_TRUE(server.get_blocked_subnets().size() == 32);
  for (const auto &entry : server.get_blocked_subnets())
  {
    auto generated = entry.first;
    epee::net_utils::ipv4_network_subnet canonical{generated.subnet(), generated.mask()};
    const auto actual = epee::serialization::store_t_to_binary(generated);
    const auto expected = epee::serialization::store_t_to_binary(canonical);
    ASSERT_FALSE(actual.empty());
    ASSERT_TRUE(std::equal(actual.begin(), actual.end(), expected.begin(), expected.end()));
  }
  ASSERT_TRUE(server.unblock_subnet(MAKE_IPV4_SUBNET(0,0,0,0,0)));
  ASSERT_TRUE(server.get_blocked_subnets().empty());
}

TEST(ban, ipv6_subnet)
{
  time_t seconds;
  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  const auto node_dir = create_temp_dir("ban-ipv6-subnet-%%%%%%%%%%%%%%%%");
  ASSERT_TRUE(!node_dir.empty());
  const epee::scope_guard auto_remove_node_dir([&node_dir](){
      remove_tree(node_dir);
    });

  const auto vm = make_regtest_options(node_dir);
  ASSERT_TRUE(server.init(vm));
  cprotocol.set_p2p_endpoint(&server);

  ASSERT_THROW((void)make_ipv6_subnet("2001:db8::", 129), std::runtime_error);
  ASSERT_TRUE(server.block_subnet(make_ipv6_subnet("2001:db8:1:2::1234", 64), 10));
  ASSERT_TRUE(server.get_blocked_ipv6_subnets().size() == 1);
  ASSERT_TRUE(server.is_host_blocked(make_ipv6_address("2001:db8:1:2::1"), &seconds));
  ASSERT_TRUE(seconds >= 9);
  ASSERT_TRUE(server.is_host_blocked(make_ipv6_address("2001:db8:1:2:ffff::1"), &seconds));
  ASSERT_FALSE(server.is_host_blocked(make_ipv6_address("2001:db8:1:3::1"), &seconds));
  ASSERT_FALSE(server.is_host_blocked(make_ipv6_address("2001:db8:1:1:ffff::1"), &seconds));
  ASSERT_FALSE(server.unblock_subnet(make_ipv6_subnet("2001:db8:1:3::", 64)));
  ASSERT_TRUE(server.get_blocked_ipv6_subnets().size() == 1);
  ASSERT_TRUE(server.unblock_subnet(make_ipv6_subnet("2001:db8:1:2::", 64)));
  ASSERT_TRUE(server.get_blocked_ipv6_subnets().empty());
  ASSERT_FALSE(server.is_host_blocked(make_ipv6_address("2001:db8:1:2::1"), &seconds));

  ASSERT_TRUE(server.block_subnet(make_ipv6_subnet("2001:db8:5:7::1", 64), 10));
  ASSERT_TRUE(server.unblock_subnet(make_ipv6_subnet("2001:db8:5:7:8000::1234", 65)));
  const auto remaining = server.get_blocked_ipv6_subnets();
  ASSERT_EQ(1, remaining.size());
  ASSERT_EQ(make_ipv6_subnet("2001:db8:5:7::", 65), remaining.begin()->first);
  ASSERT_TRUE(server.is_host_blocked(make_ipv6_address("2001:db8:5:7:7fff::1"), &seconds));
  ASSERT_FALSE(server.is_host_blocked(make_ipv6_address("2001:db8:5:7:8000::1"), &seconds));
  ASSERT_TRUE(server.unblock_subnet(make_ipv6_subnet("2001:db8:5:7::", 64)));
  ASSERT_TRUE(server.get_blocked_ipv6_subnets().empty());

  ASSERT_TRUE(server.block_subnet(make_ipv6_subnet("2001:db8::", 32), 10));
  ASSERT_TRUE(server.is_host_blocked(make_ipv6_address("2001:db8:ffff:ffff::1"), &seconds));
  ASSERT_FALSE(server.is_host_blocked(make_ipv6_address("2001:db9::1"), &seconds));
  ASSERT_TRUE(server.unblock_subnet(make_ipv6_subnet("2001:db8::", 32)));
  ASSERT_TRUE(server.get_blocked_ipv6_subnets().empty());

  ASSERT_TRUE(server.block_subnet(make_ipv6_subnet("2001:db8::", 32), 10));
  ASSERT_TRUE(server.block_host(make_ipv6_address("2001:db8:abcd::1234"), 10));
  ASSERT_TRUE(server.unblock_subnet(make_ipv6_subnet("2001:db8:abcd::", 48)));
  ASSERT_FALSE(server.is_host_blocked(make_ipv6_address("2001:db8:abcd::1"), &seconds));
  ASSERT_FALSE(server.is_host_blocked(make_ipv6_address("2001:db8:abcd::1234"), &seconds));
  ASSERT_TRUE(server.is_host_blocked(make_ipv6_address("2001:db8:abcc:ffff::1"), &seconds));
  ASSERT_TRUE(server.is_host_blocked(make_ipv6_address("2001:db8:abce::1"), &seconds));
  ASSERT_FALSE(server.get_blocked_ipv6_subnets().empty());
  ASSERT_TRUE(server.unblock_subnet(make_ipv6_subnet("2001:db8::", 32)));
  ASSERT_TRUE(server.get_blocked_ipv6_subnets().empty());

  const char *max_address = "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff";
  ASSERT_TRUE(server.block_subnet(make_ipv6_subnet(max_address, 128), 10));
  ASSERT_TRUE(server.is_host_blocked(make_ipv6_address(max_address), &seconds));
  ASSERT_TRUE(server.unblock_subnet(make_ipv6_subnet(max_address, 128)));
  ASSERT_TRUE(server.get_blocked_ipv6_subnets().empty());

  ASSERT_TRUE(server.block_subnet(make_ipv6_subnet("::", 0), 10));
  ASSERT_TRUE(server.unblock_subnet(make_ipv6_subnet(max_address, 128)));
  ASSERT_FALSE(server.is_host_blocked(make_ipv6_address(max_address), &seconds));
  ASSERT_TRUE(server.is_host_blocked(make_ipv6_address("ffff:ffff:ffff:ffff:ffff:ffff:ffff:fffe"), &seconds));
  ASSERT_TRUE(server.is_host_blocked(make_ipv6_address("::"), &seconds));
  ASSERT_EQ(128, server.get_blocked_ipv6_subnets().size());
  ASSERT_TRUE(server.unblock_subnet(make_ipv6_subnet("::", 0)));
  ASSERT_TRUE(server.get_blocked_ipv6_subnets().empty());
}

TEST(ban, ignores_port)
{
  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  cprotocol.set_p2p_endpoint(&server);

  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS_PORT(1,2,3,4,5)));
  ASSERT_TRUE(server.block_host(MAKE_IPV4_ADDRESS_PORT(1,2,3,4,5), std::numeric_limits<time_t>::max() - 1));
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS_PORT(1,2,3,4,5)));
  ASSERT_TRUE(is_blocked(server,MAKE_IPV4_ADDRESS_PORT(1,2,3,4,6)));
  ASSERT_TRUE(server.unblock_host(MAKE_IPV4_ADDRESS_PORT(1,2,3,4,5)));
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS_PORT(1,2,3,4,5)));
  ASSERT_FALSE(is_blocked(server,MAKE_IPV4_ADDRESS_PORT(1,2,3,4,6)));
}

TEST(ban, file_banlist)
{
  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  cprotocol.set_p2p_endpoint(&server);

  const auto node_dir = create_temp_dir();
  ASSERT_TRUE(!node_dir.empty());
  const epee::scope_guard auto_remove_node_dir([&node_dir](){
      boost::filesystem::remove_all(node_dir);
    });

  boost::program_options::variables_map vm;
  boost::program_options::store(
    boost::program_options::command_line_parser({
      "--data-dir",
      node_dir.string(),
      "--offline",
      "--ban-list",
      (unit_test::data_dir / "node" / "banlist_1.txt").string()
    }).options([]{
      boost::program_options::options_description options_description{};
      cryptonote::core::init_options(options_description);
      Server::init_options(options_description);
      return options_description;
    }()).run(),
    vm
  );

  ASSERT_TRUE(server.init(vm));

  // Test cases (look in the banlist_1.txt file)

  // magicfolk
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(255,255,255,0,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(128,128,128,0,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(150,75,0,0,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(99,98,0,0,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(99,98,0,255,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(99,98,1,0,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(99,98,1,0,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(99,98,255,255,9999)) );
  EXPECT_FALSE( is_blocked(server, MAKE_IPV4_ADDRESS_PORT(99,99,0,0,9999)) );

  // personal enemies
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(1,2,3,4,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(6,7,8,9,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(1,0,0,7,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(1,0,0,7,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(100,98,1,13,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(100,98,1,0,9999)) );
  EXPECT_TRUE(  is_blocked(server, MAKE_IPV4_ADDRESS_PORT(100,98,1,255,9999)) );
  EXPECT_FALSE( is_blocked(server, MAKE_IPV4_ADDRESS_PORT(100,98,2,0,9999)) );
  EXPECT_FALSE( is_blocked(server, MAKE_IPV4_ADDRESS_PORT(100,98,0,255,9999)) );
  EXPECT_TRUE(  is_blocked(server, make_ipv6_address("2001:db8:1234::1")) );
  EXPECT_TRUE(  is_blocked(server, make_ipv6_address("2001:db8:abcd::1")) );
  EXPECT_TRUE(  is_blocked(server, make_ipv6_address("2001:db8:abcd:ffff::1")) );
  EXPECT_FALSE( is_blocked(server, make_ipv6_address("2001:db8:abce::1")) );

  // angel
  EXPECT_FALSE( is_blocked(server, MAKE_IPV4_ADDRESS_PORT(007,007,007,007,9999)) );

  // random IP
  EXPECT_FALSE( is_blocked(server, MAKE_IPV4_ADDRESS_PORT(145,036,205,235,9999)) );
}

TEST(node_server, bind_same_p2p_port)
{
  struct test_data_t
  {
    test_core pr_core;
    cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol;
    std::unique_ptr<Server> server;

    test_data_t(): cprotocol(pr_core, NULL)
    {
      server.reset(new Server(cprotocol));
      cprotocol.set_p2p_endpoint(server.get());
    }
  };

  const auto new_node = []() -> std::unique_ptr<test_data_t> {
    test_data_t *d = new test_data_t;
    return std::unique_ptr<test_data_t>(d);
  };

  const auto init = [](const std::unique_ptr<test_data_t>& server, const char* port) -> bool {
    boost::program_options::options_description desc_options("Command line options");
    cryptonote::core::init_options(desc_options);
    Server::init_options(desc_options);

    const char *argv[] = {"node_server_bind_same_p2p_port_test"};
    boost::program_options::variables_map vm;
    boost::program_options::store(boost::program_options::parse_command_line(1, argv, desc_options), vm);

    vm.find(nodetool::arg_p2p_bind_port.name)->second = boost::program_options::variable_value(std::string(port), false);

    boost::program_options::notify(vm);

    return server->server->init(vm);
  };

  /*
  Use fixed test ports outside common ephemeral ranges to avoid bind
  failures from recently closed TCP connections that used the same local
  source port.
  */
  constexpr char port[] = "19080";
  constexpr char port_another[] = "19081";

  const auto node = new_node();
  EXPECT_TRUE(init(node, port));

  EXPECT_FALSE(init(new_node(), port));
  EXPECT_TRUE(init(new_node(), port_another));
}

TEST(node_server, bracketed_ipv6_bind_address)
{
  const path_t dir = create_temp_dir("ipv6-bind-%%%%%%%%%%%%%%%%");
  ASSERT_FALSE(dir.empty());
  const epee::scope_guard cleanup([&dir]{ remove_tree(dir); });

  boost::asio::io_context io;
  boost::asio::ip::tcp::acceptor reservation(io);
  ec_t ec;
  reservation.open(boost::asio::ip::tcp::v6(), ec);
  if (ec)
    GTEST_SKIP() << "IPv6 is unavailable: " << ec.message();
  reservation.bind({boost::asio::ip::address_v6::loopback(), 0}, ec);
  if (ec)
    GTEST_SKIP() << "IPv6 loopback is unavailable: " << ec.message();
  const auto port = reservation.local_endpoint().port();
  reservation.close();

  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  cprotocol.set_p2p_endpoint(&server);

  auto vm = make_regtest_options(dir);
  vm.find(cryptonote::arg_offline.name)->second = boost::program_options::variable_value(false, false);
  vm.find(nodetool::arg_p2p_bind_port.name)->second = boost::program_options::variable_value(std::string("0"), false);
  vm.find(nodetool::arg_p2p_use_ipv6.name)->second = boost::program_options::variable_value(true, false);
  vm.find(nodetool::arg_p2p_bind_ipv6_address.name)->second = boost::program_options::variable_value(std::string("[::1]"), false);
  vm.find(nodetool::arg_p2p_bind_port_ipv6.name)->second = boost::program_options::variable_value(std::to_string(port), false);
  ASSERT_TRUE(server.init(vm));

  boost::asio::ip::tcp::socket peer(io);
  peer.connect({boost::asio::ip::address_v6::loopback(), port}, ec);
  EXPECT_FALSE(ec) << ec.message();
  EXPECT_TRUE(server.deinit());
}

TEST(node_server, local_txs_need_anonymous_connection)
{
  const path_t dir = create_temp_dir("tx-proxy-%%%%%%%%%%%%%%%%");
  ASSERT_FALSE(dir.empty());
  const epee::scope_guard cleanup([&dir]{ remove_tree(dir); });

  const auto send_local_tx = [&dir](std::vector<std::string> tx_proxy) {
    test_core pr_core;
    cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
    Server server(cprotocol);
    cprotocol.set_p2p_endpoint(&server);

    auto vm = make_regtest_options(dir);
    vm.find(cryptonote::arg_offline.name)->second = boost::program_options::variable_value(false, false);
    vm.find(nodetool::arg_p2p_bind_port.name)->second = boost::program_options::variable_value(std::string("0"), false);
    vm.find(nodetool::arg_tx_proxy.name)->second = boost::program_options::variable_value(std::move(tx_proxy), false);
    EXPECT_TRUE(server.init(vm));

    nodetool::i_p2p_endpoint<cryptonote::cryptonote_connection_context>& endpoint = server;
    const auto zone = endpoint.send_txs({cryptonote::blobdata(1, 'x')}, {crypto::hash{}}, epee::net_utils::zone::invalid, boost::uuids::uuid{}, cryptonote::relay_method::local);
    EXPECT_TRUE(server.deinit());
    return zone;
  };

  EXPECT_EQ(send_local_tx({}), epee::net_utils::zone::public_);
  EXPECT_EQ(send_local_tx({"tor,127.0.0.1:9050"}), epee::net_utils::zone::invalid);
}

TEST(cryptonote_protocol_handler, race_condition)
{
  struct contexts {
    using basic = epee::net_utils::connection_context_base;
    using cryptonote = cryptonote::cryptonote_connection_context;
    using p2p = nodetool::p2p_connection_context_t<cryptonote>;
  };
  using context_t = contexts::p2p;
  using handler_t = epee::levin::async_protocol_handler<context_t>;
  using connection_t = epee::net_utils::connection<handler_t>;
  using connection_ptr = std::shared_ptr<connection_t>;
  using connections_t = std::vector<connection_ptr>;
  using shared_state_t = typename connection_t::shared_state;
  using shared_state_ptr = std::shared_ptr<shared_state_t>;
  using io_context_t = boost::asio::io_context;
  using event_t = epee::simple_event;
  using ec_t = boost::system::error_code;
  auto create_conn_pair = [](connection_ptr in, connection_ptr out) {
    using endpoint_t = boost::asio::ip::tcp::endpoint;
    using acceptor_t = boost::asio::ip::tcp::acceptor;
    io_context_t io_context;
    endpoint_t endpoint(boost::asio::ip::make_address("127.0.0.1"), 5262);
    acceptor_t acceptor(io_context);
    ec_t ec;
    acceptor.open(endpoint.protocol(), ec);
    EXPECT_EQ(ec.value(), 0);
    acceptor.set_option(boost::asio::ip::tcp::acceptor::reuse_address(true));
    acceptor.bind(endpoint, ec);
    EXPECT_EQ(ec.value(), 0);
    acceptor.listen(boost::asio::socket_base::max_listen_connections, ec);
    EXPECT_EQ(ec.value(), 0);
    out->socket().open(endpoint.protocol(), ec);
    EXPECT_EQ(ec.value(), 0);
    acceptor.async_accept(in->socket(), [](const ec_t &ec){});
    out->socket().async_connect(endpoint, [](const ec_t &ec){});
    io_context.run();
    acceptor.close(ec);
    EXPECT_EQ(ec.value(), 0);
    EXPECT_TRUE(in->start(true, true));
    EXPECT_TRUE(out->start(false, true));
    return std::make_pair<>(std::move(in), std::move(out));
  };
  auto get_conn_tag = [](connection_t &conn){
    context_t context;
    conn.get_context(context);
    return context.m_connection_id;
  };
  using work_t = boost::asio::executor_work_guard<boost::asio::io_context::executor_type>;
  using work_ptr = std::shared_ptr<work_t>;
  using workers_t = std::vector<std::thread>;
  using commands_handler_t = epee::levin::levin_commands_handler<context_t>;
  using p2p_endpoint_t = nodetool::i_p2p_endpoint<contexts::cryptonote>;
  using core_t = cryptonote::core;
  using core_ptr = std::unique_ptr<core_t>;
  using core_protocol_t = cryptonote::t_cryptonote_protocol_handler<core_t>;
  using core_protocol_ptr = std::shared_ptr<core_protocol_t>;
  using block_t = cryptonote::block;
  using diff_t = cryptonote::difficulty_type;
  using reward_t = uint64_t;
  using height_t = uint64_t;
  struct span {
    using blocks = epee::span<const block_t>;
  };
  auto get_block_template = [](
    core_t &core,
    block_t &block,
    diff_t &diff,
    reward_t &reward
  ){
    auto &storage = core.get_blockchain_storage();
    const auto height = storage.get_current_blockchain_height();
    const auto hardfork = storage.get_current_hard_fork_version();
    block.major_version = hardfork;
    block.minor_version = storage.get_ideal_hard_fork_version();
    block.prev_id = storage.get_tail_id();
    auto &db = storage.get_db();
    block.timestamp = db.get_top_block_timestamp();
    block.nonce = 0xACAB;
    block.miner_tx.vin.clear();
    block.miner_tx.vout.clear();
    block.miner_tx.extra.clear();
    block.miner_tx.version = hardfork >= 4 ? 2 : 1;
    block.miner_tx.unlock_time = height + CRYPTONOTE_MINED_MONEY_UNLOCK_WINDOW;
    block.miner_tx.vin.push_back(cryptonote::txin_gen{height});
    cryptonote::add_tx_pub_key_to_extra(block.miner_tx, {});
    cryptonote::get_block_reward(
      db.get_block_weight(height - 1),
      {},
      db.get_block_already_generated_coins(height - 1),
      reward,
      hardfork
    );
    block.miner_tx.vout.push_back(cryptonote::tx_out{reward, cryptonote::txout_to_key{}});
    diff = storage.get_difficulty_for_next_block();
  };
  struct stat {
    struct chain {
      diff_t diff;
      reward_t reward;
    };
  };
  auto add_block = [](
    core_t &core,
    const block_t &block,
    const stat::chain &stat
  ){
    core.get_blockchain_storage().get_db().batch_start({}, {});
    std::unordered_map<uint64_t, rct::key> transparent_amount_commitments;
    cryptonote::collect_transparent_amount_commitments(block.miner_tx, {}, transparent_amount_commitments);
    core.get_blockchain_storage().get_db().add_block(
      {block, cryptonote::block_to_blob(block)},
      cryptonote::get_transaction_weight(block.miner_tx),
      core.get_blockchain_storage().get_next_long_term_block_weight(
        cryptonote::get_transaction_weight(block.miner_tx)
      ),
      stat.diff,
      stat.reward,
      {},
      transparent_amount_commitments
    );
    core.get_blockchain_storage().get_db().batch_stop();
  };
  struct messages {
    struct core {
      using sync = cryptonote::CORE_SYNC_DATA;
    };
    using handshake = nodetool::COMMAND_HANDSHAKE_T<core::sync>;
  };
  struct net_node_t: commands_handler_t, p2p_endpoint_t {
    using span_t = epee::span<const uint8_t>;
    using zone_t = epee::net_utils::zone;
    using uuid_t = boost::uuids::uuid;
    using relay_t = cryptonote::relay_method;
    using blobs_t = std::vector<cryptonote::blobdata>;
    using hashes_t = std::vector<crypto::hash>;
    using id_t = nodetool::peerid_type;
    using callback_t = std::function<bool(contexts::cryptonote &, id_t, uint32_t)>;
    using address_t = epee::net_utils::network_address;
    using connections_t = std::vector<std::pair<zone_t, uuid_t>>;
    struct bans {
      using subnets = std::map<epee::net_utils::ipv4_network_subnet, time_t>;
      using hosts = std::map<std::string, time_t>;
    };
    shared_state_ptr shared_state;
    core_protocol_ptr core_protocol;
    virtual int invoke(int command, const span_t in, epee::byte_stream &out, context_t &context) override {
      if (core_protocol) {
        if (command == messages::handshake::ID) {
          return epee::net_utils::buff_to_t_adapter<void, typename messages::handshake::request, typename messages::handshake::response>(
            command,
            in,
            out,
            [this](int command, typename messages::handshake::request &in, typename messages::handshake::response &out, context_t &context){
              core_protocol->process_payload_sync_data(in.payload_data, context, true);
              core_protocol->get_payload_sync_data(out.payload_data);
              return 1;
            },
            context
          );
        }
        bool handled;
        return core_protocol->handle_invoke_map(false, command, in, out, context, handled);
      }
      else
        return {};
    }
    virtual int notify(int command, const span_t in, context_t &context) override {
      if (core_protocol) {
        bool handled;
        epee::byte_stream out;
        return core_protocol->handle_invoke_map(true, command, in, out, context, handled);
      }
      else
        return {};
    }
    virtual void callback(context_t &context) override {
      if (core_protocol)
        core_protocol->on_callback(context);
    }
    virtual void on_connection_new(context_t&) override {}
    virtual void on_connection_close(context_t &context) override {
      if (core_protocol)
        core_protocol->on_connection_close(context);
    }
    virtual ~net_node_t() override {}
    virtual bool add_host_fail(const address_t&, unsigned int = {}) override {
      return {};
    }
    virtual bool block_host(address_t address, time_t = {}, bool = {}) override {
      return {};
    }
    virtual bool drop_connection(const contexts::basic& context) override {
      if (shared_state)
        return shared_state->close(context.m_connection_id, true);
      else
        return {};
    }
    virtual bool for_connection(const uuid_t& uuid, callback_t f) override {
      if (shared_state)
        return shared_state->for_connection(uuid,[&f](context_t &context){
          return f(context, context.peer_id, context.support_flags);
        });
      else
        return {};
    }
    virtual bool invoke_notify_to_peer(int command, epee::levin::message_writer in, const contexts::basic& context) override {
      if (shared_state)
        return shared_state->send(in.finalize_notify(command), context.m_connection_id);
      else
        return {};
    }
    virtual bool relay_notify_to_list(int command, epee::levin::message_writer in, connections_t connections) override {
      if (shared_state) {
        for (auto &e: connections)
          shared_state->send(in.finalize_notify(command), e.second);
      }
      return {};
    }
    virtual bool unblock_host(const address_t&) override {
      return {};
    }
    virtual zone_t send_txs(blobs_t, hashes_t&&, const zone_t, const uuid_t&, relay_t) override {
      return {};
    }
    virtual bans::subnets get_blocked_subnets() override {
      return {};
    }
    virtual bans::hosts get_blocked_hosts() override {
      return {};
    }
    virtual uint64_t get_public_connections_count() override {
      if (shared_state)
        return shared_state->get_connections_count();
      else
        return {};
    }
    virtual void add_used_stripe_peer(const contexts::cryptonote&) override {}
    virtual void clear_used_stripe_peers() override {}
    virtual void remove_used_stripe_peer(const contexts::cryptonote&) override {}
    virtual void for_each_connection(callback_t f) override {
      if (shared_state)
        shared_state->foreach_connection([&f](context_t &context){
          return f(context, context.peer_id, context.support_flags);
        });
    }
    virtual void request_callback(const contexts::basic &context) override {
      if (shared_state)
        shared_state->request_callback(context.m_connection_id);
    }
  };
  auto conduct_handshake = [get_conn_tag](net_node_t &net_node, connection_ptr conn){
    event_t handshaked;
    net_node.shared_state->for_connection(
      get_conn_tag(*conn),
      [&handshaked, &net_node](context_t &context){
        typename messages::handshake::request msg;
        net_node.core_protocol->get_payload_sync_data(msg.payload_data);
        epee::net_utils::async_invoke_remote_command2<typename messages::handshake::response>(
          context,
          messages::handshake::ID,
          msg,
          *net_node.shared_state,
          [&handshaked, &net_node](int code, const typename messages::handshake::response &msg, context_t &context){
            EXPECT_TRUE(code >= 0);
            net_node.core_protocol->process_payload_sync_data(msg.payload_data, context, true);
            handshaked.raise();
          },
          std::chrono::milliseconds{P2P_DEFAULT_HANDSHAKE_INVOKE_TIMEOUT}
        );
        return true;
      }
    );
    handshaked.wait();
  };
  using path_t = boost::filesystem::path;
  auto remove_tree = [](const path_t &path){
    ec_t ec;
    boost::filesystem::remove_all(path, ec);
  };
  using options_t = boost::program_options::variables_map;
  struct daemon_t {
    options_t options;
    core_ptr core;
    core_protocol_ptr core_protocol;
    net_node_t net_node;
    shared_state_ptr shared_state;
    connections_t conn;
  };
  struct daemons_t {
    daemon_t main;
    daemon_t alt;
  };
  using options_description_t = boost::program_options::options_description;

  const auto dir = create_temp_dir();
  ASSERT_TRUE(not dir.empty());

  daemons_t daemon{
    {
      [&dir]{
        options_t options;
        boost::program_options::store(
          boost::program_options::command_line_parser({
            "--data-dir",
            (dir / "main").string(),
            "--disable-dns-checkpoints",
            "--check-updates=disabled",
            "--fixed-difficulty=1",
            "--block-sync-size=1",
            "--db-sync-mode=fastest:async:50000",
          }).options([]{
            options_description_t options_description{};
            cryptonote::core::init_options(options_description);
            return options_description;
          }()).run(),
          options
        );
        return options;
      }(),
      {},
      {},
      {},
      {},
      {},
    },
    {
      [&dir]{
        options_t options;
        boost::program_options::store(
          boost::program_options::command_line_parser({
            "--data-dir",
            (dir / "alt").string(),
            "--disable-dns-checkpoints",
            "--check-updates=disabled",
            "--fixed-difficulty=1",
            "--block-sync-size=1",
            "--db-sync-mode=fastest:async:50000",
          }).options([]{
            options_description_t options_description{};
            cryptonote::core::init_options(options_description);
            return options_description;
          }()).run(),
          options
        );
        return options;
      }(),
      {},
      {},
      {},
      {},
      {},
    },
  };

  io_context_t io_context;
  work_ptr work = std::make_shared<work_t>(io_context.get_executor());
  workers_t workers;
  while (workers.size() < 4) {
    workers.emplace_back([&io_context]{
      io_context.run();
    });
  }

  connection_t::set_rate_up_limit(std::numeric_limits<int64_t>::max());
  connection_t::set_rate_down_limit(std::numeric_limits<int64_t>::max());

  {
    daemon.main.core = core_ptr(new core_t(nullptr));
    daemon.main.core->init(daemon.main.options, nullptr, nullptr);
    daemon.main.net_node.core_protocol = daemon.main.core_protocol = core_protocol_ptr(new core_protocol_t(
      *daemon.main.core, &daemon.main.net_node, {}
    ));
    daemon.main.core->set_cryptonote_protocol(daemon.main.core_protocol.get());
    daemon.main.core_protocol->init(daemon.main.options);
    daemon.main.net_node.shared_state = daemon.main.shared_state = std::make_shared<shared_state_t>();
    daemon.main.shared_state->set_handler(&daemon.main.net_node);
    daemon.alt.shared_state = std::make_shared<shared_state_t>();
    daemon.alt.shared_state->set_handler(&daemon.alt.net_node);

    struct {
      event_t prepare;
      event_t check;
      event_t finish;
    } events;
    auto connections = create_conn_pair(
      connection_ptr(new connection_t(io_context, daemon.main.shared_state, {}, {})),
      connection_ptr(new connection_t(io_context, daemon.alt.shared_state, {}, {}))
    );
    {
      auto conn = connections.first;
      auto shared_state = daemon.main.shared_state;
      const auto tag = get_conn_tag(*conn);
      boost::asio::post(conn->strand_, [tag, conn, shared_state, &events]{
        shared_state->for_connection(tag, [](context_t &context){
          context.m_expect_height = -1;
          context.m_expect_response = -1;
          context.m_last_request_time = boost::date_time::min_date_time;
          context.m_score = 0;
          context.m_state = contexts::cryptonote::state_synchronizing;
          return true;
        });
        events.prepare.raise();
        events.check.wait();
        shared_state->for_connection(tag, [](context_t &context){
          EXPECT_TRUE(context.m_expect_height == -1);
          EXPECT_TRUE(context.m_expect_response == -1);
          EXPECT_TRUE(context.m_last_request_time == boost::date_time::min_date_time);
          EXPECT_TRUE(context.m_score == 0);
          EXPECT_TRUE(context.m_state == contexts::cryptonote::state_synchronizing);
          return true;
        });
        events.finish.raise();
      });
    }
    events.prepare.wait();
    daemon.main.core_protocol->on_idle();
    events.check.raise();
    events.finish.wait();

    boost::asio::post(connections.first->strand_, [connections]{
      connections.first->cancel();
    });
    boost::asio::post(connections.second->strand_, [connections]{
      connections.second->cancel();
    });
    connections.first.reset();
    connections.second.reset();
    while (daemon.main.shared_state->sock_count);
    while (daemon.alt.shared_state->sock_count);
    daemon.main.core_protocol->deinit();
    daemon.main.core->stop();
    daemon.main.core->deinit();
    daemon.main.net_node.shared_state.reset();
    daemon.main.shared_state.reset();
    daemon.main.core_protocol.reset();
    daemon.main.core.reset();
    daemon.alt.shared_state.reset();
  }

  {
    daemon.main.core = core_ptr(new core_t(nullptr));
    daemon.main.core->init(daemon.main.options, nullptr, nullptr);
    daemon.main.net_node.core_protocol = daemon.main.core_protocol = core_protocol_ptr(new core_protocol_t(
      *daemon.main.core, &daemon.main.net_node, {}
    ));
    daemon.main.core->set_cryptonote_protocol(daemon.main.core_protocol.get());
    daemon.main.core->set_checkpoints({});
    daemon.main.core_protocol->init(daemon.main.options);
    daemon.main.net_node.shared_state = daemon.main.shared_state = std::make_shared<shared_state_t>();
    daemon.main.shared_state->set_handler(&daemon.main.net_node);
    daemon.alt.core = core_ptr(new core_t(nullptr));
    daemon.alt.core->init(daemon.alt.options, nullptr, nullptr);
    daemon.alt.net_node.core_protocol = daemon.alt.core_protocol = core_protocol_ptr(new core_protocol_t(
      *daemon.alt.core, &daemon.alt.net_node, {}
    ));
    daemon.alt.core->set_cryptonote_protocol(daemon.alt.core_protocol.get());
    daemon.alt.core->set_checkpoints({});
    daemon.alt.core_protocol->init(daemon.alt.options);
    daemon.alt.net_node.shared_state = daemon.alt.shared_state = std::make_shared<shared_state_t>();
    daemon.alt.shared_state->set_handler(&daemon.alt.net_node);

    struct {
      io_context_t io_context;
      work_ptr work;
      workers_t workers;
    } check;
    check.work = std::make_shared<work_t>(check.io_context.get_executor());
    while (check.workers.size() < 2) {
      check.workers.emplace_back([&check]{
        check.io_context.run();
      });
    }
    while (daemon.main.conn.size() < 1) {
      daemon.main.conn.emplace_back(new connection_t(check.io_context, daemon.main.shared_state, {}, {}));
      daemon.alt.conn.emplace_back(new connection_t(io_context, daemon.alt.shared_state, {}, {}));
      create_conn_pair(daemon.main.conn.back(), daemon.alt.conn.back());
      conduct_handshake(daemon.alt.net_node, daemon.alt.conn.back());
    }
    struct {
      event_t prepare;
      event_t sync;
      event_t finish;
    } events;
    {
      auto conn = daemon.main.conn.back();
      auto shared_state = daemon.main.shared_state;
      const auto tag = get_conn_tag(*conn);
      boost::asio::post(conn->strand_, [tag, conn, shared_state, &events]{
        shared_state->for_connection(tag, [](context_t &context){
          EXPECT_TRUE(context.m_state == contexts::cryptonote::state_normal);
          return true;
        });
        events.prepare.raise();
        events.sync.wait();
        shared_state->for_connection(tag, [](context_t &context){
          EXPECT_TRUE(context.m_state == contexts::cryptonote::state_normal);
          return true;
        });
        events.finish.raise();
      });
    }
    events.prepare.wait();
    daemon.main.core->get_blockchain_storage().add_block_notify(
      [&events](height_t height, span::blocks blocks){
        if (height >= CRYPTONOTE_PRUNING_STRIPE_SIZE)
          events.sync.raise();
      }
    );
    {
      stat::chain stat{
        daemon.alt.core->get_blockchain_storage().get_db().get_block_cumulative_difficulty(
          daemon.alt.core->get_current_blockchain_height() - 1
        ),
        daemon.alt.core->get_blockchain_storage().get_db().get_block_already_generated_coins(
          daemon.alt.core->get_current_blockchain_height() - 1
        ),
      };
      while (daemon.alt.core->get_current_blockchain_height() < CRYPTONOTE_PRUNING_STRIPE_SIZE + CRYPTONOTE_PRUNING_TIP_BLOCKS) {
        block_t block;
        diff_t diff;
        reward_t reward;
        get_block_template(*daemon.alt.core, block, diff, reward);
        stat.diff += diff;
        stat.reward = stat.reward < (MONEY_SUPPLY - stat.reward) ? stat.reward + reward : MONEY_SUPPLY;
        add_block(*daemon.alt.core, block, stat);
        if (daemon.main.core->get_current_blockchain_height() + 1 < CRYPTONOTE_PRUNING_STRIPE_SIZE)
          add_block(*daemon.main.core, block, stat);
      }
    }
    while (daemon.main.conn.size() < 2) {
      daemon.main.conn.emplace_back(new connection_t(check.io_context, daemon.main.shared_state, {}, {}));
      daemon.alt.conn.emplace_back(new connection_t(io_context, daemon.alt.shared_state, {}, {}));
      create_conn_pair(daemon.main.conn.back(), daemon.alt.conn.back());
      conduct_handshake(daemon.alt.net_node, daemon.alt.conn.back());
    }
    events.finish.wait();

    for (;daemon.main.conn.size(); daemon.main.conn.pop_back()) {
      auto conn = daemon.main.conn.back();
      boost::asio::post(conn->strand_, [conn]{
        conn->cancel();
      });
    }
    for (;daemon.alt.conn.size(); daemon.alt.conn.pop_back()) {
      auto conn = daemon.alt.conn.back();
      boost::asio::post(conn->strand_, [conn]{
        conn->cancel();
      });
    }
    while (daemon.main.shared_state->sock_count);
    while (daemon.alt.shared_state->sock_count);
    daemon.main.core_protocol->deinit();
    daemon.main.core->stop();
    daemon.main.core->deinit();
    daemon.main.net_node.shared_state.reset();
    daemon.main.shared_state.reset();
    daemon.main.core_protocol.reset();
    daemon.main.core.reset();
    daemon.alt.core_protocol->deinit();
    daemon.alt.core->stop();
    daemon.alt.core->deinit();
    daemon.alt.net_node.shared_state.reset();
    daemon.alt.shared_state.reset();
    daemon.alt.core_protocol.reset();
    daemon.alt.core.reset();
    check.work.reset();
    for (auto& w: check.workers) {
      w.join();
    }
  }

  work.reset();
  for (auto& w: workers) {
    w.join();
  }
  remove_tree(dir);
}

TEST(node_server, race_condition)
{
  struct contexts {
    using cryptonote = cryptonote::cryptonote_connection_context;
    using p2p = nodetool::p2p_connection_context_t<cryptonote>;
  };
  using context_t = contexts::cryptonote;
  using options_t = boost::program_options::variables_map;
  using options_description_t = boost::program_options::options_description;
  using worker_t = std::thread;
  struct protocol_t {
  private:
    using p2p_endpoint_t = nodetool::i_p2p_endpoint<context_t>;
    using lock_t = std::mutex;
    using condition_t = std::condition_variable_any;
    using unique_lock_t = std::unique_lock<lock_t>;
    p2p_endpoint_t *p2p_endpoint;
    lock_t lock;
    condition_t condition;
    bool started{};
    size_t counter{};
  public:
    using payload_t = cryptonote::CORE_SYNC_DATA;
    using blob_t = cryptonote::blobdata;
    using connection_context = context_t;
    using payload_type = payload_t;
    using relay_t = cryptonote::relay_method;
    using string_t = std::string;
    using span_t = epee::span<const uint8_t>;
    using blobs_t = epee::span<const cryptonote::blobdata>;
    using connections_t = std::list<cryptonote::connection_info>;
    using block_queue_t = cryptonote::block_queue;
    using stripes_t = std::pair<uint32_t, uint32_t>;
    using byte_stream_t = epee::byte_stream;
    struct core_events_t: cryptonote::i_core_events {
      uint64_t get_current_blockchain_height() const override { return {}; }
      bool is_synchronized() const override { return {}; }
      void on_transactions_relayed(blobs_t blobs, relay_t relay) override {}
    };
    int handle_invoke_map(bool is_notify, int command, const span_t in, byte_stream_t &out, context_t &context, bool &handled) {
      return {};
    }
    bool on_idle() {
      if (not p2p_endpoint)
        return {};
      {
        unique_lock_t guard(lock);
        if (not started)
          started = true;
        else
          return {};
      }
      std::vector<blob_t> txs(128 / 64 * 1024 * 1024, blob_t(1, 'x'));
      worker_t worker([this]{
        p2p_endpoint->for_each_connection(
          [this](context_t &, uint64_t, uint32_t){
            {
              unique_lock_t guard(lock);
              ++counter;
              condition.notify_all();
              condition.wait(guard, [this]{ return counter >= 3; });
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
            return false;
          }
        );
      });
      {
        unique_lock_t guard(lock);
        ++counter;
        condition.notify_all();
        condition.wait(guard, [this]{ return counter >= 3; });
        ++counter;
        condition.notify_all();
        condition.wait(guard, [this]{ return counter >= 5; });
      }
      std::vector<crypto::hash> tx_hashes(txs.size());
      EXPECT_EQ(p2p_endpoint->send_txs(
        std::move(txs),
        std::move(tx_hashes),
        epee::net_utils::zone::public_,
        {},
        relay_t::fluff
      ), epee::net_utils::zone::public_);
      worker.join();
      return {};
    }
    bool init(const options_t &options) { return {}; }
    bool deinit() { return {}; }
    void set_p2p_endpoint(p2p_endpoint_t *p2p_endpoint) {
      this->p2p_endpoint = p2p_endpoint;
    }
    bool process_payload_sync_data(const payload_t &payload, contexts::p2p &context, bool is_inital) {
      context.m_state = context_t::state_normal;
      context.m_expected_heights.resize(512 * 1024);
      {
        unique_lock_t guard(lock);
        ++counter;
        condition.notify_all();
        condition.wait(guard, [this]{ return counter >= 3; });
        ++counter;
        condition.notify_all();
        condition.wait(guard, [this]{ return counter >= 5; });
      }
      return true;
    }
    bool get_payload_sync_data(blob_t &blob) { return {}; }
    bool get_payload_sync_data(payload_t &payload) { return {}; }
    bool on_callback(context_t &context) { return {}; }
    core_events_t &get_core(){ static core_events_t core_events; return core_events;}
    void log_connections() {}
    connections_t get_connections() { return {}; }
    const block_queue_t &get_block_queue() const {
      static block_queue_t block_queue;
      return block_queue;
    }
    void stop() {}
    void on_connection_close(context_t &context) {}
    void set_max_out_peers(epee::net_utils::zone zone, unsigned int max) {}
    bool no_sync() const { return {}; }
    void set_no_sync(bool value) {}
    string_t get_peers_overview() const { return {}; }
    stripes_t get_next_needed_pruning_stripe() const { return {}; }
    bool needs_new_sync_connections(epee::net_utils::zone zone) const { return {}; }
    bool is_synchronized() const { return {}; }
    bool is_busy_syncing() { return {}; }
  };
  using node_server_t = nodetool::node_server<protocol_t>;
  auto conduct_test = [](protocol_t &protocol){
    struct messages {
      struct core {
        using sync = cryptonote::CORE_SYNC_DATA;
      };
      using handshake = nodetool::COMMAND_HANDSHAKE_T<core::sync>;
    };
    using handler_t = epee::levin::async_protocol_handler<context_t>;
    using connection_t = epee::net_utils::connection<handler_t>;
    using connection_ptr = std::shared_ptr<connection_t>;
    using shared_state_t = typename connection_t::shared_state;
    using shared_state_ptr = std::shared_ptr<shared_state_t>;
    using io_context_t = boost::asio::io_context;
    using work_t = boost::asio::executor_work_guard<boost::asio::io_context::executor_type>;
    using work_ptr = std::shared_ptr<work_t>;
    using workers_t = std::vector<std::thread>;
    using endpoint_t = boost::asio::ip::tcp::endpoint;
    using ec_t = boost::system::error_code;
    using event_t = epee::simple_event;
    struct command_handler_t: epee::levin::levin_commands_handler<context_t> {
      using span_t = epee::span<const uint8_t>;
      using byte_stream_t = epee::byte_stream;
      int invoke(int, const span_t, byte_stream_t &, context_t &) override { return {}; }
      int notify(int, const span_t, context_t &) override { return {}; }
      void callback(context_t &) override {}
      void on_connection_new(context_t &) override {}
      void on_connection_close(context_t &) override {}
      ~command_handler_t() override {}
      static void destroy(epee::levin::levin_commands_handler<context_t>* ptr) { delete ptr; }
    };
    io_context_t io_context;
    work_ptr work = std::make_shared<work_t>(io_context.get_executor());
    workers_t workers;
    while (workers.size() < 4) {
      workers.emplace_back([&io_context]{
        io_context.run();
      });
    }
    boost::asio::post(io_context, [&]{
      protocol.on_idle();
    });
    boost::asio::post(io_context, [&]{
      protocol.on_idle();
    });
    shared_state_ptr shared_state = std::make_shared<shared_state_t>();
    shared_state->set_handler(new command_handler_t, &command_handler_t::destroy);
    connection_ptr conn{new connection_t(io_context, shared_state, {}, {})};
    endpoint_t endpoint(boost::asio::ip::make_address("127.0.0.1"), 19082);
    ec_t ec;
    conn->socket().connect(endpoint, ec);
    ASSERT_EQ(ec.value(), 0) << "connect to 127.0.0.1:19082 failed: " << ec.message();
    conn->start({}, {});
    context_t context;
    conn->get_context(context);
    event_t handshaked;
    typename messages::handshake::request_t msg{{
      ::config::NETWORK_ID,
      19083,
    }};
    msg.node_data.peer_id = 42;
    epee::net_utils::async_invoke_remote_command2<typename messages::handshake::response>(
      context,
      messages::handshake::ID,
      msg,
      *shared_state,
      [conn, &handshaked](int code, const typename messages::handshake::response &msg, context_t &context){
        EXPECT_TRUE(code >= 0);
        handshaked.raise();
      },
      std::chrono::milliseconds{P2P_DEFAULT_HANDSHAKE_INVOKE_TIMEOUT}
    );
    handshaked.wait();
    boost::asio::post(conn->strand_, [conn]{
      conn->cancel();
    });
    conn.reset();
    work.reset();
    for (auto& w: workers) {
      w.join();
    }
  };
  using path_t = boost::filesystem::path;
  using ec_t = boost::system::error_code;
  auto remove_tree = [](const path_t &path){
    ec_t ec;
    boost::filesystem::remove_all(path, ec);
  };
  const auto dir = create_temp_dir();
  ASSERT_TRUE(not dir.empty());
  protocol_t protocol{};
  node_server_t node_server(protocol);
  protocol.set_p2p_endpoint(&node_server);
  ASSERT_TRUE(node_server.init(
    [&dir]{
      options_t options;
      boost::program_options::store(
        boost::program_options::command_line_parser({
          "--p2p-bind-ip=127.0.0.1",
          "--p2p-bind-port=19082",
          "--out-peers=0",
          "--data-dir",
          dir.string(),
          "--add-exclusive-node=127.0.0.1:19082",
          "--check-updates=disabled",
          "--disable-dns-checkpoints",
        }).options([]{
          options_description_t options_description{};
          cryptonote::core::init_options(options_description);
          node_server_t::init_options(options_description);
          return options_description;
        }()).run(),
        options
      );
      return options;
    }()
  ));
  worker_t worker([&]{
    node_server.run();
  });
  conduct_test(protocol);
  node_server.send_stop_signal();
  worker.join();
  node_server.deinit();
  remove_tree(dir);
}

TEST(regtest, isolates_p2p_state_from_mainnet_data_dir)
{
  const path_t dir = create_temp_dir("regtest-%%%%%%%%%%%%%%%%");
  ASSERT_TRUE(!dir.empty());
  const epee::scope_guard cleanup([&dir]{
    remove_tree(dir);
  });

  nodetool::peerlist_types peers{};
  peers.white.push_back(make_peer(MAKE_IPV4_ADDRESS_PORT(11, 22, 33, 44, 18080), 1, 100));
  peers.gray.push_back(make_peer(MAKE_IPV4_ADDRESS_PORT(55, 66, 77, 88, 18080), 2, 200));

  const path_t mainnet_state = dir / P2P_NET_DATA_FILENAME;
  ASSERT_TRUE(nodetool::peerlist_storage{}.store(mainnet_state.string(), peers));

  test_core pr_core;
  cryptonote::t_cryptonote_protocol_handler<test_core> cprotocol(pr_core, NULL);
  Server server(cprotocol);
  cprotocol.set_p2p_endpoint(&server);

  const auto vm = make_regtest_options(dir);
  ASSERT_TRUE(server.init(vm));
  ASSERT_EQ(0u, server.get_public_white_peers_count());
  ASSERT_EQ(0u, server.get_public_gray_peers_count());
  ASSERT_TRUE(server.deinit());

  const path_t regtest_state = dir / "fake" / P2P_NET_DATA_FILENAME;
  ASSERT_TRUE(boost::filesystem::exists(regtest_state));

  auto base_storage = nodetool::peerlist_storage::open(mainnet_state.string());
  ASSERT_TRUE(bool(base_storage));
  nodetool::peerlist_types base_public = base_storage->take_zone(epee::net_utils::zone::public_);
  EXPECT_EQ(1u, base_public.white.size());
  EXPECT_EQ(1u, base_public.gray.size());

  auto regtest_storage = nodetool::peerlist_storage::open(regtest_state.string());
  ASSERT_TRUE(bool(regtest_storage));
  nodetool::peerlist_types regtest_public = regtest_storage->take_zone(epee::net_utils::zone::public_);
  EXPECT_TRUE(regtest_public.white.empty());
  EXPECT_TRUE(regtest_public.gray.empty());
}

namespace
{
  class target_test_core : public test_core
  {
  public:
    uint64_t target_height = 0;
    bool safe_sync = false;
    bool known_block = false;
    bool synchronized = false;

    uint64_t get_target_blockchain_height() const { return target_height; }
    void set_target_blockchain_height(uint64_t height) { target_height = height; }
    void safesyncmode(bool safe) { safe_sync = safe; }
    bool have_block(const crypto::hash&, int* where = nullptr) const
    {
      if (known_block && where)
        *where = HAVE_BLOCK_MAIN_CHAIN;
      return known_block;
    }
    void on_synchronized() { synchronized = true; }
  };

  struct target_test_p2p : nodetool::p2p_endpoint_stub<cryptonote::cryptonote_connection_context>
  {
    std::vector<cryptonote::cryptonote_connection_context*> connections;

    void for_each_connection(std::function<bool(cryptonote::cryptonote_connection_context&, nodetool::peerid_type, uint32_t)> f) override
    {
      for (auto* connection : connections)
        if (!f(*connection, 0, 0))
          break;
    }
  };

  void set_test_address(cryptonote::cryptonote_connection_context& context, boost::uuids::uuid id,
    const epee::net_utils::network_address& address)
  {
    static_cast<epee::net_utils::connection_context_base&>(context) =
      epee::net_utils::connection_context_base{id, address, false, false};
  }
}

TEST(cryptonote_protocol_handler, hidden_peers_do_not_select_sync_pruning_stripe)
{
  target_test_core core;
  core.target_height = 100000;
  target_test_p2p p2p;
  cryptonote::t_cryptonote_protocol_handler<target_test_core> handler{core, &p2p};
  ASSERT_TRUE(handler.init(make_regtest_options(".")));
  handler.set_max_out_peers(epee::net_utils::zone::public_, 12);

  std::array<cryptonote::cryptonote_connection_context, 3> peers;
  for (size_t i = 0; i < peers.size(); ++i)
  {
    boost::uuids::uuid id{};
    id.data[0] = i + 1;
    set_test_address(peers[i], id, net::tor_address::unknown());
    peers[i].set_state_normal();
    peers[i].m_remote_blockchain_height = core.target_height;
    p2p.connections.push_back(&peers[i]);
  }

  EXPECT_EQ(handler.get_next_needed_pruning_stripe(), (std::make_pair(1u, 1u)));

  for (size_t i = 0; i < peers.size(); ++i)
  {
    boost::uuids::uuid id{};
    id.data[0] = i + 1;
    set_test_address(peers[i], id, MAKE_IPV4_ADDRESS_PORT(203, 0, 113, i + 1, 18080));
  }
  EXPECT_EQ(handler.get_next_needed_pruning_stripe(), (std::make_pair(1u, 2u)));
}

TEST(cryptonote_protocol_handler, pruning_stripe_selection_checks_peer_heights)
{
  constexpr uint64_t boundary = CRYPTONOTE_PRUNING_STRIPE_SIZE;
  target_test_core core;
  core.current_height = boundary - 6;
  core.target_height = 100000;
  target_test_p2p p2p;
  cryptonote::t_cryptonote_protocol_handler<target_test_core> handler{core, &p2p};
  ASSERT_TRUE(handler.init(make_regtest_options(".")));
  handler.set_max_out_peers(epee::net_utils::zone::public_, 12);

  std::array<cryptonote::cryptonote_connection_context, 4> peers;
  for (size_t i = 0; i < peers.size(); ++i)
  {
    auto &peer = peers[i];
    set_test_address(peer, crypto::rand<boost::uuids::uuid>(), MAKE_IPV4_ADDRESS(203, 0, 113, i + 1));
    peer.set_state_normal();
    peer.m_remote_blockchain_height = core.target_height;
    peer.m_pruning_seed = tools::make_pruning_seed(i < 3 ? 1 : 2, CRYPTONOTE_PRUNING_LOG_STRIPES);
  }

  // Start looking for stripe 2 once three peers can serve the current block.
  p2p.connections = {&peers[0], &peers[1], &peers[2]};
  for (const uint32_t seed : {0u, tools::make_pruning_seed(1, CRYPTONOTE_PRUNING_LOG_STRIPES)})
  {
    peers[0].m_pruning_seed = seed;
    peers[0].m_remote_blockchain_height = core.current_height;
    EXPECT_EQ(handler.get_next_needed_pruning_stripe().second, 1u);
    peers[0].m_remote_blockchain_height = core.current_height + 1;
    EXPECT_EQ(handler.get_next_needed_pruning_stripe().second, 2u);
  }

  // The stripe 2 peer must have the first block in that stripe.
  p2p.connections.push_back(&peers.back());
  peers.back().m_remote_blockchain_height = boundary;
  EXPECT_EQ(handler.get_next_needed_pruning_stripe().second, 2u);
  peers.back().m_remote_blockchain_height = boundary + 1;
  EXPECT_EQ(handler.get_next_needed_pruning_stripe().second, 1u);
}

TEST(cryptonote_protocol_handler, rotate_peers_at_first_unscheduled_height)
{
  constexpr uint64_t boundary = CRYPTONOTE_PRUNING_STRIPE_SIZE;
  for (const uint64_t height : {boundary - 6, boundary, boundary + 1})
  {
    SCOPED_TRACE(height);
    known_top_test_core core;
    core.current_height = boundary - 6;
    core.target_height = 100000;
    struct counting_p2p : target_test_p2p
    {
      boost::uuids::uuid dropped{};
      bool drop_connection(const epee::net_utils::connection_context_base& ctx) override
      {
        dropped = ctx.m_connection_id;
        return true;
      }
    } p2p;
    cryptonote::t_cryptonote_protocol_handler<known_top_test_core> handler{core, &p2p};
    ASSERT_TRUE(handler.init(make_regtest_options(".")));
    handler.set_max_out_peers(epee::net_utils::zone::public_, 5);

    // All slots are in use. Three peers serve stripe 1 and one each serves stripes 2 and 3.
    const std::array<uint32_t, 5> stripes{{1, 1, 1, 2, 3}};
    std::array<cryptonote::cryptonote_connection_context, 5> peers;
    for (size_t i = 0; i < peers.size(); ++i)
    {
      auto &peer = peers[i];
      set_test_address(peer, crypto::rand<boost::uuids::uuid>(), MAKE_IPV4_ADDRESS(203, 0, 113, i + 1));
      peer.set_state_normal();
      peer.m_pruning_seed = tools::make_pruning_seed(stripes[i], CRYPTONOTE_PRUNING_LOG_STRIPES);
      peer.m_remote_blockchain_height = stripes[i] == 2 ? height : core.target_height;
      p2p.connections.push_back(&peer);
    }

    auto &owner = peers.front();
    auto &candidate = peers.back();
    std::vector<crypto::hash> page{core.main_top};
    for (uint64_t h = core.current_height; h < boundary; ++h)
      page.push_back(crypto::rand<crypto::hash>());
    for (auto *peer : {&owner, &candidate})
    {
      peer->m_expected_heights_start = core.current_height - 1;
      peer->m_expected_heights = page;
      peer->m_next_needed_offset = 1;
      peer->m_last_response_height = boundary - 1;
      peer->m_callback_request_count = 1;
      peer->m_state = cryptonote::cryptonote_connection_context::state_standby;
    }

    // Schedule the end of stripe 1 without advancing the chain.
    ASSERT_TRUE(handler.on_callback(owner));
    ASSERT_EQ(handler.get_block_queue().get_next_needed_height(core.current_height), boundary);
    ASSERT_EQ(handler.get_next_needed_pruning_stripe().first, 2u);
    ASSERT_TRUE(p2p.dropped.is_nil());

    // Rotate the stripe 3 peer only if the stripe 2 peer cannot serve the first gap.
    ASSERT_TRUE(handler.on_callback(candidate));
    EXPECT_EQ(p2p.dropped, height > boundary ? boost::uuids::nil_uuid() : candidate.m_connection_id);
  }
}

TEST(node_server, hidden_peer_selection_ignores_sync_pruning_stripe)
{
  const path_t dir = create_temp_dir("hidden-pruning-%%%%%%%%%%%%%%%%");
  ASSERT_FALSE(dir.empty());
  const epee::scope_guard cleanup([&dir]{ remove_tree(dir); });

  target_test_core core;
  core.target_height = 100000;
  cryptonote::t_cryptonote_protocol_handler<target_test_core> protocol{core, nullptr};
  nodetool::node_server<decltype(protocol)> server{protocol};
  protocol.set_p2p_endpoint(&server);

  auto vm = make_regtest_options(dir);
  vm.find(cryptonote::arg_offline.name)->second = boost::program_options::variable_value(false, false);
  vm.find(nodetool::arg_p2p_bind_port.name)->second = boost::program_options::variable_value(std::string("0"), false);
  vm.find(nodetool::arg_tx_proxy.name)->second = boost::program_options::variable_value(std::vector<std::string>{"tor,127.0.0.1:9050,1"}, false);
  ASSERT_TRUE(server.init(vm));
  const epee::scope_guard deinit{[&server]{ server.deinit(); }};
  ASSERT_EQ(protocol.get_next_needed_pruning_stripe().second, 1u);

  auto& tor = server.add_zone(epee::net_utils::zone::tor);
  auto peer = make_peer(MONERO_UNWRAP(net::tor_address::make("vww6ybal4bd7szmgncyruucpgfkqahzddi37ktceo3ah7ngmcopnpyyd.onion", 18080)), 1, std::time(nullptr));
  peer.pruning_seed = tools::make_pruning_seed(2, CRYPTONOTE_PRUNING_LOG_STRIPES);
  ASSERT_TRUE(tor.m_peerlist.append_with_peer_white(peer));
  ASSERT_EQ(tor.m_peerlist.get_white_peers_count(), 1u);

  static std::atomic<bool> attempted{false};
  attempted = false;
  using context_t = nodetool::p2p_connection_context_t<cryptonote::cryptonote_connection_context>;
  tor.m_connect = [](auto&, const auto& remote, auto) -> boost::optional<context_t> {
    if (remote.get_zone() == epee::net_utils::zone::tor && remote.port() == 18080)
      attempted = true;
    return boost::none;
  };

  std::thread worker{[&server]{ server.run(); }};
  for (unsigned int i = 0; i < 50 && !attempted; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds{100});
  server.send_stop_signal();
  worker.join();
  EXPECT_TRUE(attempted);
}

static void check_standby_peer_retries_missing_fork_suffix(uint64_t chain_height)
{
  known_top_test_core core;
  target_test_p2p p2p;
  cryptonote::t_cryptonote_protocol_handler<known_top_test_core> handler{core, &p2p};
  ASSERT_TRUE(handler.init(make_regtest_options(".")));
  cryptonote::cryptonote_connection_context owner, standby;
  set_test_address(owner, crypto::rand<boost::uuids::uuid>(), MAKE_IPV4_ADDRESS(203, 0, 113, 1));
  set_test_address(standby, crypto::rand<boost::uuids::uuid>(), MAKE_IPV4_ADDRESS(203, 0, 113, 2));
  p2p.connections = {&owner, &standby};

  const auto prefix = crypto::rand<crypto::hash>();
  const auto next = crypto::rand<crypto::hash>();
  const auto last = crypto::rand<crypto::hash>();
  core.target_height = 6;
  for (auto* peer : p2p.connections)
  {
    peer->m_state = cryptonote::cryptonote_connection_context::state_standby;
    peer->m_callback_request_count = 1;
    peer->m_expected_heights = {core.main_top, prefix, next};
    peer->m_next_needed_offset = 1;
  }
  owner.m_expected_heights.push_back(last);
  owner.m_remote_blockchain_height = core.target_height;
  owner.m_last_response_height = 3;
  standby.m_remote_blockchain_height = 3;
  standby.m_last_response_height = 2;

  ASSERT_TRUE(handler.on_callback(owner));
  ASSERT_EQ(owner.m_requested_objects.size(), 3u);
  ASSERT_TRUE(handler.on_callback(standby));
  ASSERT_EQ(standby.m_state, cryptonote::cryptonote_connection_context::state_standby);
  EXPECT_TRUE(standby.m_requested_objects.empty());

  core.current_height = chain_height;
  core.alt_top = prefix;
  handler.get_block_queue().foreach([](const cryptonote::block_queue::span &span) {
    span.time -= boost::posix_time::minutes(1);
    return true;
  });
  ++standby.m_callback_request_count;
  ASSERT_TRUE(handler.on_callback(standby));
  EXPECT_EQ(standby.m_expect_height, 2u);
  EXPECT_EQ(standby.m_requested_objects.size(), 1u);
  EXPECT_EQ(standby.m_requested_objects.count(next), 1u);
}

TEST(cryptonote_protocol_handler, standby_peer_retries_missing_fork_suffix)
{
  check_standby_peer_retries_missing_fork_suffix(1);
  check_standby_peer_retries_missing_fork_suffix(5);
}

TEST(cryptonote_protocol_handler, hidden_peer_does_not_retain_target_and_restores_safe_sync)
{
  target_test_core core;
  target_test_p2p p2p;
  cryptonote::t_cryptonote_protocol_handler<target_test_core> handler{core, &p2p};
  ASSERT_TRUE(handler.init(make_regtest_options(".")));
  cryptonote::cryptonote_connection_context hidden, public_peer;
  boost::uuids::uuid hidden_id{}, public_id{};
  hidden_id.data[0] = 1;
  public_id.data[0] = 2;
  set_test_address(hidden, hidden_id, net::tor_address::unknown());
  set_test_address(public_peer, public_id, MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 1, 18080));
  p2p.connections = {&hidden, &public_peer};

  cryptonote::CORE_SYNC_DATA data{};
  data.current_height = 8;
  ASSERT_TRUE(handler.process_payload_sync_data(data, hidden, true));
  ASSERT_EQ(hidden.m_state, cryptonote::cryptonote_connection_context::state_normal);
  EXPECT_EQ(core.target_height, 0u);

  data.current_height = 10;
  ASSERT_TRUE(handler.process_payload_sync_data(data, public_peer, true));
  ASSERT_EQ(public_peer.m_state, cryptonote::cryptonote_connection_context::state_synchronizing);
  ASSERT_EQ(core.target_height, 10u);

  handler.on_connection_close(public_peer);
  EXPECT_EQ(core.target_height, 0u);
  EXPECT_TRUE(core.safe_sync);
  EXPECT_EQ(hidden.m_remote_blockchain_height, 8u);
}

TEST(cryptonote_protocol_handler, public_peer_retains_sync_target)
{
  for (const auto state : {cryptonote::cryptonote_connection_context::state_normal,
                           cryptonote::cryptonote_connection_context::state_standby,
                           cryptonote::cryptonote_connection_context::state_synchronizing})
  {
    SCOPED_TRACE(static_cast<int>(state));
    target_test_core core;
    target_test_p2p p2p;
    cryptonote::t_cryptonote_protocol_handler<target_test_core> handler{core, &p2p};
    ASSERT_TRUE(handler.init(make_regtest_options(".")));
    cryptonote::cryptonote_connection_context tor, i2p, public_peer, closing;
    boost::uuids::uuid tor_id{}, i2p_id{}, public_id{}, closing_id{};
    tor_id.data[0] = 1;
    i2p_id.data[0] = 2;
    public_id.data[0] = 3;
    closing_id.data[0] = 4;
    set_test_address(tor, tor_id, MONERO_UNWRAP(net::tor_address::make("vww6ybal4bd7szmgncyruucpgfkqahzddi37ktceo3ah7ngmcopnpyyd.onion", 18080)));
    set_test_address(i2p, i2p_id, MONERO_UNWRAP(net::i2p_address::make("vww6ybal4bd7szmgncyruucpgfkqahzddi37ktceo3ah7ngmcopn.b32.i2p")));
    set_test_address(public_peer, public_id, MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 1, 18080));
    set_test_address(closing, closing_id, MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 2, 18080));
    tor.set_state_normal();
    i2p.set_state_normal();
    public_peer.m_state = state;
    closing.m_state = cryptonote::cryptonote_connection_context::state_synchronizing;
    tor.m_remote_blockchain_height = 12;
    i2p.m_remote_blockchain_height = 13;
    public_peer.m_remote_blockchain_height = 9;
    closing.m_remote_blockchain_height = core.target_height = 14;
    p2p.connections = {&tor, &i2p, &public_peer, &closing};

    handler.on_connection_close(closing);
    EXPECT_EQ(core.target_height, 9u);
    EXPECT_FALSE(core.safe_sync);
  }
}

TEST(cryptonote_protocol_handler, higher_hidden_peer_does_not_block_known_public_top)
{
  target_test_core core;
  target_test_p2p p2p;
  cryptonote::t_cryptonote_protocol_handler<target_test_core> handler{core, &p2p};
  ASSERT_TRUE(handler.init(make_regtest_options(".")));
  cryptonote::cryptonote_connection_context tor, i2p, public_peer, closing;
  boost::uuids::uuid tor_id{}, i2p_id{}, public_id{}, closing_id{};
  tor_id.data[0] = 1;
  i2p_id.data[0] = 2;
  public_id.data[0] = 3;
  closing_id.data[0] = 4;
  set_test_address(tor, tor_id, MONERO_UNWRAP(net::tor_address::make("vww6ybal4bd7szmgncyruucpgfkqahzddi37ktceo3ah7ngmcopnpyyd.onion", 18080)));
  set_test_address(i2p, i2p_id, MONERO_UNWRAP(net::i2p_address::make("vww6ybal4bd7szmgncyruucpgfkqahzddi37ktceo3ah7ngmcopn.b32.i2p")));
  set_test_address(public_peer, public_id, MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 1, 18080));
  set_test_address(closing, closing_id, MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 2, 18080));
  tor.set_state_normal();
  i2p.set_state_normal();
  closing.m_state = cryptonote::cryptonote_connection_context::state_synchronizing;
  tor.m_remote_blockchain_height = 8;
  i2p.m_remote_blockchain_height = 9;
  closing.m_remote_blockchain_height = core.target_height = 10;
  p2p.connections = {&tor, &i2p, &public_peer, &closing};

  handler.on_connection_close(closing);
  ASSERT_EQ(core.target_height, 0u);
  EXPECT_TRUE(core.safe_sync);
  p2p.connections = {&tor, &i2p, &public_peer};

  core.known_block = true;
  cryptonote::CORE_SYNC_DATA data{};
  data.current_height = core.get_current_blockchain_height();
  ASSERT_TRUE(handler.process_payload_sync_data(data, public_peer, true));
  EXPECT_TRUE(core.synchronized);
  EXPECT_TRUE(handler.is_synchronized());

  p2p.connections = {&tor, &public_peer};
  handler.on_connection_close(i2p);
  EXPECT_EQ(core.target_height, 0u);
  p2p.connections = {&public_peer};
  handler.on_connection_close(tor);
  EXPECT_EQ(core.target_height, 0u);
  EXPECT_TRUE(handler.is_synchronized());
}

TEST(cryptonote_protocol_handler, public_sync_below_hidden_height_restarts_bulk_sync)
{
  target_test_core core;
  target_test_p2p p2p;
  cryptonote::t_cryptonote_protocol_handler<target_test_core> handler{core, &p2p};
  ASSERT_TRUE(handler.init(make_regtest_options(".")));
  cryptonote::cryptonote_connection_context hidden, closing, public_peer;
  boost::uuids::uuid hidden_id{}, closing_id{}, public_id{};
  hidden_id.data[0] = 1;
  closing_id.data[0] = 2;
  public_id.data[0] = 3;
  set_test_address(hidden, hidden_id, MONERO_UNWRAP(net::tor_address::make("vww6ybal4bd7szmgncyruucpgfkqahzddi37ktceo3ah7ngmcopnpyyd.onion", 18080)));
  set_test_address(closing, closing_id, MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 1, 18080));
  set_test_address(public_peer, public_id, MAKE_IPV4_ADDRESS_PORT(203, 0, 113, 2, 18080));
  hidden.set_state_normal();
  hidden.m_remote_blockchain_height = 101;
  p2p.connections = {&hidden, &closing};
  core.safe_sync = true;

  cryptonote::CORE_SYNC_DATA data{};
  data.current_height = 101;
  ASSERT_TRUE(handler.process_payload_sync_data(data, closing, true));
  ASSERT_EQ(core.target_height, 101u);
  ASSERT_FALSE(core.safe_sync);

  handler.on_connection_close(closing);
  ASSERT_EQ(core.target_height, 0u);
  ASSERT_TRUE(core.safe_sync);

  p2p.connections = {&hidden, &public_peer};
  data.current_height = 81;
  ASSERT_TRUE(handler.process_payload_sync_data(data, public_peer, true));
  EXPECT_EQ(public_peer.m_state, cryptonote::cryptonote_connection_context::state_synchronizing);
  EXPECT_EQ(core.target_height, 81u);
  EXPECT_FALSE(core.safe_sync);
}

TEST_F(tx_relay_protocol_test, inventory_before_handshake_is_ignored)
{
  cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
  inventory.t = {crypto::hash{1}};
  context.m_remote_blockchain_height = 2;
  context.m_state = context_type::state_before_handshake;
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
  EXPECT_TRUE(endpoint.notifications.empty());

  context.set_state_normal();
  context.m_tx_request_notification = 1;
  ++context.m_callback_request_count;
  ASSERT_TRUE(protocol.on_callback(context));
  EXPECT_TRUE(endpoint.notifications.empty());
}

TEST_F(tx_relay_protocol_test, near_tip_inventory_waits_until_connection_is_normal)
{
  context.m_remote_blockchain_height = core.get_current_blockchain_height() + 2;
  char id = 1;
  for (const auto state : {context_type::state_synchronizing, context_type::state_standby})
  {
    SCOPED_TRACE(static_cast<int>(state));
    cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
    inventory.t = {crypto::hash{id++}};
    endpoint.notifications.clear();
    context.m_state = state;
    ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
    EXPECT_TRUE(endpoint.notifications.empty());

    context.set_state_normal();
    context.m_tx_request_notification = 1;
    ++context.m_callback_request_count;
    ASSERT_TRUE(protocol.on_callback(context));
    ASSERT_EQ(endpoint.notifications.size(), 1u);
    EXPECT_EQ(endpoint.notifications.back().peer, context.m_connection_id);
    EXPECT_EQ(endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>().t, inventory.t);
  }
}

TEST_F(tx_relay_protocol_test, inventory_from_far_ahead_is_ignored)
{
  cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
  inventory.t = {crypto::hash{1}};
  context.m_remote_blockchain_height = core.get_current_blockchain_height() + 3;
  context.m_state = context_type::state_synchronizing;
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
  EXPECT_TRUE(endpoint.notifications.empty());

  context.m_remote_blockchain_height = core.get_current_blockchain_height();
  context.set_state_normal();
  context.m_tx_request_notification = 1;
  ++context.m_callback_request_count;
  ASSERT_TRUE(protocol.on_callback(context));
  EXPECT_TRUE(endpoint.notifications.empty());
}

TEST_F(tx_relay_protocol_test, deferred_inventory_does_not_block_normal_peer)
{
  cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
  inventory.t = {crypto::hash{1}};
  context.m_remote_blockchain_height = 2;
  context.m_state = context_type::state_synchronizing;
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
  EXPECT_TRUE(endpoint.notifications.empty());

  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, other_context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 1u);
  EXPECT_EQ(endpoint.notifications.back().peer, other_context.m_connection_id);
  EXPECT_EQ(endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>().t, inventory.t);

  context.set_state_normal();
  context.m_tx_request_notification = 1;
  ++context.m_callback_request_count;
  ASSERT_TRUE(protocol.on_callback(context));
  EXPECT_EQ(endpoint.notifications.size(), 1u);
}

TEST_F(tx_relay_protocol_test, complement_hashes_survive_entering_sync)
{
  core.complement_hashes = {crypto::hash{1}};
  cryptonote::NOTIFY_GET_TXPOOL_COMPLEMENT::request request{};
  ASSERT_EQ(notify<cryptonote::NOTIFY_GET_TXPOOL_COMPLEMENT>(request, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 1u);
  auto response = endpoint.notifications.back().get<cryptonote::NOTIFY_TX_POOL_HASH>();
  endpoint.notifications.clear();

  cryptonote::CORE_SYNC_DATA sync{};
  sync.current_height = 2;
  ASSERT_TRUE(protocol.process_payload_sync_data(sync, context, false));
  ASSERT_EQ(context.m_state, context_type::state_synchronizing);
  ASSERT_EQ(endpoint.callbacks.size(), 1u);
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(response, context), 1);
  EXPECT_TRUE(endpoint.notifications.empty());

  context.set_state_normal();
  context.m_tx_request_notification = 1;
  drain_callbacks();
  ASSERT_EQ(endpoint.notifications.size(), 1u);
  EXPECT_EQ(endpoint.notifications.back().peer, context.m_connection_id);
  EXPECT_EQ(endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>().t, response.t);
}

TEST_F(tx_relay_protocol_test, new_stripe_callback_releases_pending_pool_requests)
{
  cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
  inventory.t = {crypto::hash{1}};
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 1);

  context.m_callback_request_count = 1;
  context.m_new_stripe_notification = 1;
  context.m_last_request_time = boost::posix_time::microsec_clock::universal_time();
  ASSERT_TRUE(protocol.on_callback(context));
  ASSERT_EQ(context.m_state, context_type::state_synchronizing);
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, other_context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 2);
  EXPECT_EQ(endpoint.notifications.back().peer, other_context.m_connection_id);
}

TEST_F(tx_relay_protocol_test, resuming_sync_does_not_reuse_request_nonce)
{
  cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
  inventory.t = {crypto::hash{1}};
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 1);
  const auto first = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();

  cryptonote::CORE_SYNC_DATA sync{};
  sync.current_height = 2;
  ASSERT_TRUE(protocol.process_payload_sync_data(sync, context, false));
  context.set_state_normal();
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 2);
  const auto second = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();
  ASSERT_GT(second.n, first.n);

  cryptonote::NOTIFY_NEW_TRANSACTIONS::request response{};
  response.dandelionpp_fluff = true;
  response.nonce = first.n;
  EXPECT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(response, context), 1);
  EXPECT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, other_context), 1);
  EXPECT_EQ(endpoint.notifications.size(), 2);

  response.nonce = second.n;
  EXPECT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(response, context), 1);
  drain_callbacks();
  ASSERT_EQ(endpoint.notifications.size(), 3);
  EXPECT_EQ(endpoint.notifications.back().peer, other_context.m_connection_id);
}

TEST_F(tx_relay_protocol_test, queued_requests_wait_for_connection_callback)
{
  cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
  inventory.t = {crypto::hash{1}};
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 1);
  const auto first = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, other_context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 1);

  cryptonote::NOTIFY_NEW_TRANSACTIONS::request response{};
  response.nonce = first.n;
  ASSERT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(response, context), 1);
  EXPECT_EQ(endpoint.notifications.size(), 1);
  ASSERT_EQ(endpoint.callbacks.size(), 2);

  drain_callbacks();
  ASSERT_EQ(endpoint.notifications.size(), 2);
  EXPECT_EQ(endpoint.notifications.back().peer, other_context.m_connection_id);
  EXPECT_EQ(endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>().t, inventory.t);
  EXPECT_EQ(context.m_callback_request_count.load(), 0u);
  EXPECT_EQ(other_context.m_callback_request_count.load(), 0u);
}

TEST_F(tx_relay_protocol_test, queued_requests_recheck_sync_state_before_flying)
{
  const crypto::hash first_hash{1}, second_hash{2};
  cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
  inventory.t = {second_hash};
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, other_context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 1);
  const auto before_sync = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();

  inventory.t = {first_hash};
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 2);
  const auto first = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, other_context), 1);

  cryptonote::NOTIFY_NEW_TRANSACTIONS::request response{};
  response.nonce = first.n;
  ASSERT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(response, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 2);
  ASSERT_EQ(endpoint.callbacks.size(), 2);

  // The peer enters sync after queue work is scheduled but before its callback runs.
  cryptonote::CORE_SYNC_DATA sync{};
  sync.current_height = 2;
  ASSERT_TRUE(protocol.process_payload_sync_data(sync, other_context, false));
  ASSERT_EQ(other_context.m_state, context_type::state_synchronizing);
  other_context.m_last_request_time = boost::posix_time::microsec_clock::universal_time();
  drain_callbacks();
  EXPECT_EQ(endpoint.notifications.size(), 2);

  // Cancellation lets another peer serve the old in-flight request immediately.
  inventory.t = {second_hash};
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 3);
  EXPECT_EQ(endpoint.notifications.back().peer, context.m_connection_id);
  const auto replacement = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();
  EXPECT_EQ(replacement.t, inventory.t);

  response.nonce = replacement.n;
  ASSERT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(response, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 3);
  other_context.set_state_normal();
  drain_callbacks();
  ASSERT_EQ(endpoint.notifications.size(), 4);
  EXPECT_EQ(endpoint.notifications.back().peer, other_context.m_connection_id);
  const auto retried = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();
  EXPECT_GT(retried.n, before_sync.n);
  ASSERT_EQ(retried.t.size(), 2);
  EXPECT_NE(std::find(retried.t.begin(), retried.t.end(), first_hash), retried.t.end());
  EXPECT_NE(std::find(retried.t.begin(), retried.t.end(), second_hash), retried.t.end());
  EXPECT_EQ(context.m_callback_request_count.load(), 0u);
  EXPECT_EQ(other_context.m_callback_request_count.load(), 0u);
}

TEST_F(tx_relay_protocol_test, new_stripe_takes_priority_over_queued_requests)
{
  cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
  inventory.t = {crypto::hash{1}};
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 1);
  const auto first = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, other_context), 1);

  cryptonote::NOTIFY_NEW_TRANSACTIONS::request response{};
  response.nonce = first.n;
  ASSERT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(response, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 1);
  ASSERT_EQ(endpoint.callbacks.size(), 2);

  // Both notifications are consumed by the same connection callback.
  other_context.m_new_stripe_notification = 1;
  other_context.m_last_request_time = boost::posix_time::microsec_clock::universal_time();
  drain_callbacks();
  EXPECT_EQ(other_context.m_state, context_type::state_synchronizing);
  EXPECT_EQ(endpoint.notifications.size(), 1);
  EXPECT_EQ(other_context.m_callback_request_count.load(), 0u);
}

TEST_F(tx_relay_protocol_test, queued_request_callbacks_are_coalesced)
{
  const crypto::hash first_hash{1}, second_hash{2};
  cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
  inventory.t = {first_hash};
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 1);
  const auto first = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();
  inventory.t = {second_hash};
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 2);
  const auto second = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();
  inventory.t = {first_hash, second_hash};
  ASSERT_EQ(notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, other_context), 1);

  cryptonote::NOTIFY_NEW_TRANSACTIONS::request response{};
  response.nonce = first.n;
  ASSERT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(response, context), 1);
  ASSERT_EQ(endpoint.callbacks.size(), 2);
  response.nonce = second.n;
  ASSERT_EQ(notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(response, context), 1);
  EXPECT_EQ(endpoint.callbacks.size(), 2);
  EXPECT_EQ(context.m_callback_request_count.load(), 1u);
  EXPECT_EQ(other_context.m_callback_request_count.load(), 1u);
  EXPECT_EQ(endpoint.notifications.size(), 2);

  drain_callbacks();
  ASSERT_EQ(endpoint.notifications.size(), 3);
  EXPECT_EQ(endpoint.notifications.back().peer, other_context.m_connection_id);
  const auto requested = endpoint.notifications.back().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();
  ASSERT_EQ(requested.t.size(), 2);
  EXPECT_NE(std::find(requested.t.begin(), requested.t.end(), first_hash), requested.t.end());
  EXPECT_NE(std::find(requested.t.begin(), requested.t.end(), second_hash), requested.t.end());
  EXPECT_TRUE(endpoint.callbacks.empty());
  EXPECT_EQ(context.m_callback_request_count.load(), 0u);
  EXPECT_EQ(other_context.m_callback_request_count.load(), 0u);
}

TEST_F(tx_relay_protocol_test, request_txpool_complement_after_last_public_peer_disconnects)
{
  constexpr int complement = cryptonote::NOTIFY_GET_TXPOOL_COMPLEMENT::ID;
  core.known_top = true;
  cryptonote::CORE_SYNC_DATA sync{};
  sync.current_height = core.get_current_blockchain_height();
  set_test_address(other_context, other_context.m_connection_id, net::tor_address::unknown());

  ASSERT_TRUE(protocol.process_payload_sync_data(sync, context, true));
  ASSERT_EQ(endpoint.notifications.size(), 1u);
  ASSERT_EQ(endpoint.notifications.front().command, complement);
  endpoint.notifications.clear();

  // The remaining Tor peer cannot provide a txpool complement.
  protocol.on_connection_close(context);
  ASSERT_EQ(core.target_height, 0u);
  endpoint.connections = {{&other_context, P2P_SUPPORT_FLAGS}};
  ASSERT_TRUE(protocol.process_payload_sync_data(sync, other_context, true));
  EXPECT_TRUE(endpoint.notifications.empty());

  // Request the complement once when a public peer returns, even with Tor still connected.
  endpoint.connections.emplace_back(&context, P2P_SUPPORT_FLAGS);
  ASSERT_TRUE(protocol.process_payload_sync_data(sync, context, true));
  ASSERT_EQ(endpoint.notifications.size(), 1u);
  EXPECT_EQ(endpoint.notifications.front().command, complement);
  EXPECT_EQ(endpoint.notifications.front().peer, context.m_connection_id);
  endpoint.notifications.clear();
  ASSERT_TRUE(protocol.process_payload_sync_data(sync, context, true));
  EXPECT_TRUE(endpoint.notifications.empty());

  // Losing the last public peer again must work even when the target is already zero.
  ASSERT_EQ(core.target_height, 0u);
  protocol.on_connection_close(context);
  endpoint.connections = {{&other_context, P2P_SUPPORT_FLAGS}};
  protocol.on_connection_close(other_context);
  endpoint.connections = {{&context, P2P_SUPPORT_FLAGS}};
  ASSERT_TRUE(protocol.process_payload_sync_data(sync, context, true));
  ASSERT_EQ(endpoint.notifications.size(), 1u);
  EXPECT_EQ(endpoint.notifications.front().command, complement);
}

TEST_F(tx_relay_protocol_test, no_txpool_refresh_while_a_public_peer_remains)
{
  core.known_top = true;
  cryptonote::CORE_SYNC_DATA sync{};
  sync.current_height = core.get_current_blockchain_height();
  ASSERT_TRUE(protocol.process_payload_sync_data(sync, context, true));
  ASSERT_EQ(endpoint.notifications.size(), 1u);
  endpoint.notifications.clear();

  // A handshaken public peer still counts even if it reports height zero.
  ASSERT_EQ(other_context.m_remote_blockchain_height, 0u);
  protocol.on_connection_close(context);
  ASSERT_EQ(core.target_height, 0u);
  ASSERT_TRUE(protocol.process_payload_sync_data(sync, context, true));
  EXPECT_TRUE(endpoint.notifications.empty());
}

TEST_F(tx_relay_protocol_test, complement_uses_hashes_for_v2_peers)
{
  core.complement_hashes = {crypto::hash{1}};
  cryptonote::NOTIFY_GET_TXPOOL_COMPLEMENT::request request{};

  ASSERT_EQ(1, notify<cryptonote::NOTIFY_GET_TXPOOL_COMPLEMENT>(request, context));
  EXPECT_EQ(1u, core.complement_calls);
  ASSERT_EQ(1u, endpoint.notifications.size());
  const auto response = endpoint.notifications.front().get<cryptonote::NOTIFY_TX_POOL_HASH>();
  EXPECT_EQ(core.complement_hashes, response.t);
}

TEST_F(tx_relay_protocol_test, complement_packets_respect_their_command_limits)
{
  core.known_top = true;
  core.pool_hashes.resize(150000);
  cryptonote::CORE_SYNC_DATA sync{};
  sync.current_height = core.get_current_blockchain_height();
  ASSERT_TRUE(protocol.process_payload_sync_data(sync, context, true));
  ASSERT_EQ(endpoint.notifications.size(), 1u);
  const auto& notification = endpoint.notifications.front();
  EXPECT_LE(notification.payload.size(), cryptonote::get_command_max_bytes(cryptonote::NOTIFY_GET_TXPOOL_COMPLEMENT::ID));
  auto request = notification.get<cryptonote::NOTIFY_GET_TXPOOL_COMPLEMENT>();
  EXPECT_GT(request.hashes.size(), 80000u);
  EXPECT_LT(request.hashes.size(), core.pool_hashes.size());

  core.complement_hashes = core.pool_hashes;
  endpoint.notifications.clear();
  ASSERT_EQ(notify<cryptonote::NOTIFY_GET_TXPOOL_COMPLEMENT>(request, context), 1);
  ASSERT_EQ(endpoint.notifications.size(), 1u);
  const auto& response_notification = endpoint.notifications.front();
  EXPECT_LE(response_notification.payload.size(), cryptonote::get_command_max_bytes(cryptonote::NOTIFY_TX_POOL_HASH::ID));
  const auto response = response_notification.get<cryptonote::NOTIFY_TX_POOL_HASH>();
  EXPECT_FALSE(response.t.empty());
  EXPECT_LT(response.t.size(), request.hashes.size());
}

TEST_F(tx_relay_protocol_test, complement_ignored_for_legacy_peers)
{
  core.complement_hashes = {crypto::hash{1}};

  for (const uint32_t flags : {uint32_t{0}, uint32_t{P2P_SUPPORT_FLAG_FLUFFY_BLOCKS}})
  {
    endpoint.connections.front().second = flags;
    endpoint.notifications.clear();
    cryptonote::NOTIFY_GET_TXPOOL_COMPLEMENT::request request{};

    ASSERT_EQ(1, notify<cryptonote::NOTIFY_GET_TXPOOL_COMPLEMENT>(request, context));
    EXPECT_EQ(0u, core.complement_calls);
    EXPECT_TRUE(endpoint.notifications.empty());
  }
}

TEST_F(tx_relay_protocol_test, stem_receipt_preserves_queued_public_request)
{
  const cryptonote::transaction tx{};
  cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
  inventory.t = {cryptonote::get_transaction_hash(tx)};
  context.m_state = context_type::state_synchronizing;
  ASSERT_EQ(1, notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context));
  ASSERT_TRUE(endpoint.notifications.empty());

  cryptonote::NOTIFY_NEW_TRANSACTIONS::request stem{};
  stem.dandelionpp_fluff = false;
  stem.txs = {cryptonote::tx_to_blob(tx)};
  core.tx_results = {true};
  ASSERT_EQ(1, notify<cryptonote::NOTIFY_NEW_TRANSACTIONS>(stem, other_context));
  ASSERT_EQ(1u, core.handled_txs);

  context.set_state_normal();
  context.m_tx_request_notification = 1;
  ++context.m_callback_request_count;
  ASSERT_TRUE(protocol.on_callback(context));
  ASSERT_EQ(1u, endpoint.notifications.size());
  EXPECT_EQ(inventory.t, endpoint.notifications.front().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>().t);
}

TEST_F(tx_relay_protocol_test, inventory_does_not_reveal_private_transactions)
{
  const cryptonote::relay_method methods[] = {
    cryptonote::relay_method::none,
    cryptonote::relay_method::local,
    cryptonote::relay_method::stem,
    cryptonote::relay_method::forward,
    cryptonote::relay_method::block,
    cryptonote::relay_method::fluff
  };
  char id = 1;
  for (const auto state : {context_type::state_normal, context_type::state_synchronizing, context_type::state_standby})
  {
    SCOPED_TRACE(static_cast<int>(state));
    for (const auto method : methods)
    {
      SCOPED_TRACE(static_cast<int>(method));
      const crypto::hash held{id++};
      const crypto::hash unknown{id++};
      core.pool_txs.emplace(held, std::make_pair(cryptonote::blobdata("held transaction"), method));
      endpoint.notifications.clear();
      context.m_state = state;
      cryptonote::NOTIFY_TX_POOL_HASH::request inventory{};
      inventory.t = {held, unknown};
      ASSERT_EQ(1, notify<cryptonote::NOTIFY_TX_POOL_HASH>(inventory, context));
      if (state != context_type::state_normal)
      {
        EXPECT_TRUE(endpoint.notifications.empty());
        context.set_state_normal();
        context.m_tx_request_notification = 1;
        ++context.m_callback_request_count;
        ASSERT_TRUE(protocol.on_callback(context));
      }
      ASSERT_EQ(1u, endpoint.notifications.size());
      const auto request = endpoint.notifications.front().get<cryptonote::NOTIFY_REQUEST_TX_POOL_TXS>();
      const bool broadcasted = method == cryptonote::relay_method::block || method == cryptonote::relay_method::fluff;
      const std::vector<crypto::hash> expected = broadcasted ?
        std::vector<crypto::hash>{unknown} : std::vector<crypto::hash>{held, unknown};
      EXPECT_EQ(expected.size(), request.t.size());
      for (const auto& hash : expected)
        EXPECT_NE(std::find(request.t.begin(), request.t.end(), hash), request.t.end());
    }
  }
}

namespace
{
  crypto::hash pruning_test_hash(uint64_t height)
  {
    crypto::hash hash{};
    std::memcpy(hash.data, &height, sizeof(height));
    return hash;
  }

  class pruning_test_core : public test_core
  {
  public:
    uint64_t target_height = 3000000;
    uint64_t checkpoint_end = 3000000;
    uint64_t weights_end = 3000000;
    uint32_t pruning_seed = tools::make_pruning_seed(1, CRYPTONOTE_PRUNING_LOG_STRIPES);

    uint64_t get_target_blockchain_height() const { return target_height; }
    uint32_t get_blockchain_pruning_seed() const { return pruning_seed; }
    uint64_t get_earliest_ideal_height_for_version(uint8_t) const { return 1000000; }
    bool is_within_compiled_block_hash_area(uint64_t height) const { return height < checkpoint_end; }
    bool has_block_weights(uint64_t height, uint64_t count) const
    {
      return height < weights_end && count <= weights_end - height;
    }
    bool have_block(const crypto::hash& hash, int* where = nullptr) const
    {
      if (hash != pruning_test_hash(current_height - 1))
        return false;
      if (where)
        *where = HAVE_BLOCK_MAIN_CHAIN;
      return true;
    }
    bool have_block_unlocked(const crypto::hash& hash, int* where = nullptr) const
    {
      return have_block(hash, where);
    }
    crypto::hash get_block_id_by_height(uint64_t height) const { return pruning_test_hash(height); }
    uint64_t prevalidate_block_hashes(uint64_t, const std::vector<crypto::hash>& hashes, const std::vector<uint64_t>&)
    {
      return hashes.size();
    }
    bool get_short_chain_history(std::list<crypto::hash>& hashes, uint64_t& height) const
    {
      height = current_height;
      hashes.push_back(pruning_test_hash(current_height - 1));
      return true;
    }
  };

  struct pruning_test_p2p : nodetool::p2p_endpoint_stub<cryptonote::cryptonote_connection_context>
  {
    using context_t = cryptonote::cryptonote_connection_context;
    std::vector<context_t*> connections;
    std::vector<std::pair<boost::uuids::uuid, cryptonote::NOTIFY_REQUEST_GET_OBJECTS::request>> requests;
    std::vector<cryptonote::NOTIFY_REQUEST_CHAIN::request> chain_requests;
    bool decoded = true;
    unsigned int drops = 0;

    void for_each_connection(std::function<bool(context_t&, nodetool::peerid_type, uint32_t)> f) override
    {
      for (auto* connection : connections)
        if (!f(*connection, 0, 0))
          break;
    }
    bool for_connection(const boost::uuids::uuid& id,
      std::function<bool(context_t&, nodetool::peerid_type, uint32_t)> f) override
    {
      for (auto* connection : connections)
        if (connection->m_connection_id == id)
          return f(*connection, 0, 0);
      return false;
    }
    bool invoke_notify_to_peer(int command, epee::levin::message_writer message,
      const epee::net_utils::connection_context_base& context) override
    {
      if (command == cryptonote::NOTIFY_REQUEST_GET_OBJECTS::ID)
      {
        auto bytes = message.finalize_notify(command);
        bytes.remove_prefix(sizeof(epee::levin::bucket_head2));
        cryptonote::NOTIFY_REQUEST_GET_OBJECTS::request request{};
        decoded &= epee::serialization::load_t_from_binary(request,
          epee::span<const uint8_t>{bytes.data(), bytes.size()});
        requests.emplace_back(context.m_connection_id, std::move(request));
      }
      else if (command == cryptonote::NOTIFY_REQUEST_CHAIN::ID)
      {
        auto bytes = message.finalize_notify(command);
        bytes.remove_prefix(sizeof(epee::levin::bucket_head2));
        cryptonote::NOTIFY_REQUEST_CHAIN::request request{};
        decoded &= epee::serialization::load_t_from_binary(request,
          epee::span<const uint8_t>{bytes.data(), bytes.size()});
        chain_requests.push_back(std::move(request));
      }
      return true;
    }
    bool drop_connection(const epee::net_utils::connection_context_base&) override
    {
      ++drops;
      return true;
    }
  };

  struct pruning_test_fixture
  {
    pruning_test_core core;
    pruning_test_p2p p2p;
    cryptonote::t_cryptonote_protocol_handler<pruning_test_core> handler{core, &p2p};
    cryptonote::cryptonote_connection_context peer, second_peer;

    pruning_test_fixture()
    {
      // Next needed block is on stripe 6; peers retain stripe 7.
      core.current_height = 2020000;
      init_peer(peer, 1, 7);
      init_peer(second_peer, 2, 7);
      p2p.connections = {&peer, &second_peer};
    }

    void init_peer(cryptonote::cryptonote_connection_context& context, uint8_t id, uint32_t stripe)
    {
      boost::uuids::uuid uuid{};
      uuid.data[0] = id;
      set_test_address(context, uuid, MAKE_IPV4_ADDRESS_PORT(203, 0, 113, id, 18080));
      context.m_state = cryptonote::cryptonote_connection_context::state_synchronizing;
      context.m_remote_blockchain_height = core.get_target_blockchain_height();
      context.m_pruning_seed = tools::make_pruning_seed(stripe, CRYPTONOTE_PRUNING_LOG_STRIPES);
    }

    bool init()
    {
      auto vm = make_regtest_options(".");
      vm.find(cryptonote::arg_sync_pruned_blocks.name)->second = boost::program_options::variable_value(true, false);
      handler.set_max_out_peers(epee::net_utils::zone::public_, P2P_DEFAULT_CONNECTIONS_COUNT);
      return handler.init(vm);
    }

    bool receive_chain(cryptonote::cryptonote_connection_context& context, uint64_t blocks = 100)
    {
      cryptonote::NOTIFY_RESPONSE_CHAIN_ENTRY::request response{};
      response.start_height = core.current_height - 1;
      response.total_height = core.get_target_blockchain_height();
      for (uint64_t height = response.start_height; height <= response.start_height + blocks; ++height)
        response.m_block_ids.push_back(pruning_test_hash(height));
      response.m_block_weights.resize(response.m_block_ids.size(), 1000);
      context.m_expect_height = core.current_height;
      context.m_expect_response = cryptonote::NOTIFY_RESPONSE_CHAIN_ENTRY::ID;

      epee::byte_slice blob;
      if (!epee::serialization::store_t_to_binary(response, blob))
        return false;
      epee::byte_stream out;
      bool handled = false;
      const int result = handler.handle_invoke_map(true, cryptonote::NOTIFY_RESPONSE_CHAIN_ENTRY::ID,
        epee::span<const uint8_t>{blob.data(), blob.size()}, out, context, handled);
      return handled && result > 0 && p2p.decoded;
    }
  };
}

TEST(cryptonote_protocol_handler, pruned_sync_chain_requests_include_pruned_hashes)
{
  for (const bool has_checkpoints : {false, true})
  {
    SCOPED_TRACE(has_checkpoints);
    pruning_test_fixture fixture;
    fixture.core.weights_end = 0;
    if (!has_checkpoints)
      fixture.core.checkpoint_end = 0;
    ASSERT_TRUE(fixture.init());
    fixture.peer.m_callback_request_count = 1;
    fixture.peer.m_last_request_time = boost::posix_time::not_a_date_time;
    ASSERT_TRUE(fixture.handler.on_callback(fixture.peer));
    ASSERT_TRUE(fixture.p2p.decoded);
    ASSERT_EQ(fixture.p2p.chain_requests.size(), 1u);
    // Clipping hashes can hide a pruned predecessor of the next full block.
    EXPECT_TRUE(fixture.p2p.chain_requests.front().prune);
  }
}

TEST(cryptonote_protocol_handler, pruned_sync_fetches_next_chain_entry_without_weights)
{
  pruning_test_fixture fixture;
  auto& peer = fixture.peer;
  fixture.p2p.connections = {&peer};
  fixture.core.current_height = 2023424 - HASH_OF_HASHES_STEP; // Stripe 6.
  fixture.core.weights_end = fixture.core.current_height;
  peer.m_pruning_seed = tools::make_pruning_seed(8, CRYPTONOTE_PRUNING_LOG_STRIPES);
  ASSERT_TRUE(fixture.init());

  // The previous page is consumed. The next chain entry supplies the missing weights.
  peer.m_expected_heights_start = peer.m_last_response_height = fixture.core.current_height - 1;
  peer.m_expected_heights = {pruning_test_hash(peer.m_last_response_height)};
  peer.clear_needed_objects();
  peer.m_num_requested = 1;
  peer.m_state = cryptonote::cryptonote_connection_context::state_standby;
  peer.m_callback_request_count = 1;
  ASSERT_TRUE(fixture.handler.on_callback(peer));
  ASSERT_TRUE(fixture.p2p.decoded);
  EXPECT_EQ(fixture.p2p.drops, 0u);
  EXPECT_TRUE(fixture.p2p.requests.empty());
  ASSERT_EQ(fixture.p2p.chain_requests.size(), 1u);
  EXPECT_TRUE(fixture.p2p.chain_requests.front().prune);
}

TEST(cryptonote_protocol_handler, pruned_sync_falls_back_to_available_full_data)
{
  for (const bool missing_checkpoints : {false, true})
  {
    SCOPED_TRACE(missing_checkpoints);
    pruning_test_fixture fixture;
    if (missing_checkpoints)
      fixture.core.checkpoint_end = 0;
    else
      fixture.core.weights_end = 0;
    ASSERT_TRUE(fixture.init());
    ASSERT_TRUE(fixture.receive_chain(fixture.peer));
    EXPECT_TRUE(fixture.p2p.requests.empty());
    EXPECT_EQ(fixture.peer.m_state, cryptonote::cryptonote_connection_context::state_standby);
    EXPECT_FALSE(fixture.handler.get_block_queue().requested(pruning_test_hash(fixture.core.current_height), fixture.core.current_height));

    fixture.second_peer.m_pruning_seed = tools::make_pruning_seed(6, CRYPTONOTE_PRUNING_LOG_STRIPES);
    ASSERT_TRUE(fixture.receive_chain(fixture.second_peer));
    ASSERT_EQ(fixture.p2p.requests.size(), 1u);
    const auto& request = fixture.p2p.requests.front().second;
    EXPECT_FALSE(request.prune);
    ASSERT_FALSE(request.blocks.empty());
    EXPECT_EQ(request.blocks.front(), pruning_test_hash(fixture.core.current_height));
    EXPECT_EQ(fixture.p2p.drops, 0u);
  }
}

TEST(cryptonote_protocol_handler, pruned_sync_full_span_can_enter_unpruned_tip)
{
  pruning_test_fixture fixture;
  fixture.core.target_height = 106500;
  fixture.core.current_height = 100999;
  fixture.peer.m_remote_blockchain_height = fixture.core.target_height;
  fixture.peer.m_pruning_seed = tools::make_pruning_seed(1, CRYPTONOTE_PRUNING_LOG_STRIPES);
  ASSERT_TRUE(fixture.init());
  ASSERT_TRUE(fixture.receive_chain(fixture.peer, 2));
  ASSERT_EQ(fixture.p2p.requests.size(), 1u);
  const auto& request = fixture.p2p.requests.front().second;
  EXPECT_FALSE(request.prune);
  ASSERT_EQ(request.blocks.size(), 2u);
  EXPECT_EQ(request.blocks.front(), pruning_test_hash(100999));
  EXPECT_EQ(request.blocks.back(), pruning_test_hash(101000));
  EXPECT_EQ(fixture.p2p.drops, 0u);
}

TEST(cryptonote_protocol_handler, pruned_sync_respects_local_stripe_near_peer_tip)
{
  pruning_test_fixture fixture;
  const uint64_t boundary = 2023424; // First block on stripe 7.
  fixture.core.current_height = boundary - 1;
  fixture.core.pruning_seed = tools::make_pruning_seed(7, CRYPTONOTE_PRUNING_LOG_STRIPES);
  fixture.peer.m_pruning_seed = tools::make_pruning_seed(8, CRYPTONOTE_PRUNING_LOG_STRIPES);
  fixture.peer.m_remote_blockchain_height = fixture.core.target_height = boundary + HASH_OF_HASHES_STEP;
  ASSERT_TRUE(fixture.init());

  // A peer still syncing may only have pruned data even near its own tip.
  ASSERT_TRUE(fixture.receive_chain(fixture.peer, HASH_OF_HASHES_STEP + 1));
  ASSERT_EQ(fixture.p2p.requests.size(), 1u);
  const auto& request = fixture.p2p.requests.front().second;
  EXPECT_TRUE(request.prune);
  ASSERT_EQ(request.blocks.size(), 1u);
  EXPECT_EQ(request.blocks.front(), pruning_test_hash(boundary - 1));
  EXPECT_EQ(fixture.p2p.drops, 0u);
}

TEST(cryptonote_protocol_handler, pruned_sync_keeps_checkpoint_tip_unpruned)
{
  for (const bool inside_tip : {false, true})
  {
    SCOPED_TRACE(inside_tip);
    pruning_test_fixture fixture;
    // The peer is far ahead, but the last requested block is just before or at the local cutoff.
    const uint64_t end = fixture.core.current_height + 2;
    fixture.core.checkpoint_end = end + CRYPTONOTE_PRUNING_TIP_BLOCKS - (inside_tip ? 1 : 0);
    fixture.core.weights_end = end;
    fixture.peer.m_pruning_seed = tools::make_pruning_seed(6, CRYPTONOTE_PRUNING_LOG_STRIPES);
    ASSERT_TRUE(fixture.init());
    ASSERT_TRUE(fixture.receive_chain(fixture.peer, 2));
    ASSERT_EQ(fixture.p2p.requests.size(), 1u);
    const auto& request = fixture.p2p.requests.front().second;
    ASSERT_EQ(request.blocks.size(), 2u);
    EXPECT_EQ(request.blocks.back(), pruning_test_hash(end - 1));
    EXPECT_EQ(request.prune, !inside_tip);
    EXPECT_EQ(fixture.p2p.drops, 0u);
  }
}

TEST(cryptonote_protocol_handler, pruned_sync_page_crosses_checkpoint_cutoff)
{
  const size_t count = BLOCKS_SYNCHRONIZING_DEFAULT_COUNT;
  const uint64_t boundary = 2023424; // First block on stripe 7.
  for (size_t prefix = 1; prefix < count; ++prefix)
  {
    SCOPED_TRACE(prefix);
    pruning_test_fixture fixture;
    fixture.core.checkpoint_end = boundary + CRYPTONOTE_PRUNING_STRIPE_SIZE;
    const uint64_t cutoff = fixture.core.checkpoint_end - CRYPTONOTE_PRUNING_TIP_BLOCKS;
    fixture.core.current_height = cutoff - prefix;
    fixture.second_peer.m_pruning_seed = tools::make_pruning_seed(6, CRYPTONOTE_PRUNING_LOG_STRIPES);
    ASSERT_TRUE(fixture.init());

    // Take the pruned prefix before jumping ahead to the first peer's next full stripe.
    ASSERT_TRUE(fixture.receive_chain(fixture.peer, boundary + HASH_OF_HASHES_STEP - fixture.core.current_height));
    ASSERT_EQ(fixture.p2p.requests.size(), 1u);
    const auto& first = fixture.p2p.requests.front().second;
    EXPECT_TRUE(first.prune);
    ASSERT_EQ(first.blocks.size(), prefix);
    EXPECT_EQ(first.blocks.back(), pruning_test_hash(cutoff - 1));

    ASSERT_TRUE(fixture.receive_chain(fixture.second_peer, count));
    ASSERT_EQ(fixture.p2p.requests.size(), 2u);
    const auto& second = fixture.p2p.requests.back().second;
    EXPECT_FALSE(second.prune);
    ASSERT_EQ(second.blocks.size(), count - prefix);
    EXPECT_EQ(second.blocks.front(), pruning_test_hash(cutoff));
    EXPECT_EQ(fixture.p2p.drops, 0u);
  }
}

TEST(cryptonote_protocol_handler, pruned_sync_rechecks_after_requested_prefix)
{
  const uint64_t boundary = 2023424; // First block on stripe 7.
  for (const bool limit_checkpoints : {false, true})
  {
    SCOPED_TRACE(limit_checkpoints);
    pruning_test_fixture fixture;
    fixture.core.current_height = boundary - BLOCKS_SYNCHRONIZING_DEFAULT_COUNT;
    if (limit_checkpoints)
      fixture.core.checkpoint_end = boundary + CRYPTONOTE_PRUNING_TIP_BLOCKS;
    else
      fixture.core.weights_end = boundary;
    fixture.peer.m_pruning_seed = fixture.second_peer.m_pruning_seed =
      tools::make_pruning_seed(6, CRYPTONOTE_PRUNING_LOG_STRIPES);
    ASSERT_TRUE(fixture.init());

    // Skipping reserved blocks must not bypass the checkpoint/weight boundary.
    ASSERT_TRUE(fixture.receive_chain(fixture.peer, BLOCKS_SYNCHRONIZING_DEFAULT_COUNT));
    ASSERT_EQ(fixture.p2p.requests.size(), 1u);
    ASSERT_TRUE(fixture.p2p.requests.front().second.prune);
    ASSERT_TRUE(fixture.handler.get_block_queue().requested(pruning_test_hash(boundary - 1), boundary - 1));
    ASSERT_TRUE(fixture.receive_chain(fixture.second_peer, 2 * BLOCKS_SYNCHRONIZING_DEFAULT_COUNT));

    EXPECT_FALSE(fixture.handler.get_block_queue().requested(pruning_test_hash(boundary), boundary));
    for (const auto& entry : fixture.p2p.requests)
      for (const auto& hash : entry.second.blocks)
        EXPECT_NE(hash, pruning_test_hash(boundary));
  }
}

namespace nodetool { template class node_server<cryptonote::t_cryptonote_protocol_handler<test_core>>; }
namespace cryptonote { template class t_cryptonote_protocol_handler<test_core>; }
