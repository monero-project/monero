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

#include "gtest/gtest.h"

#include <memory>
#include <string>

#include "net/http.h"
#include "wallet/message_transporter.h"

namespace
{
  // Keeps the XML-RPC request body instead of sending it to PyBitmessage
  class capturing_http_client : public net::http::client
  {
    epee::net_utils::http::http_response_info response;

  public:
    std::string request;

    capturing_http_client()
    {
      response.m_response_code = 200;
      response.m_body = "<?xml version=\"1.0\"?><methodResponse><params><param><value>"
        "<string>Sent</string></value></param></params></methodResponse>";
    }

    bool invoke(const boost::string_ref uri, const boost::string_ref method, const boost::string_ref body,
      std::chrono::milliseconds timeout, const epee::net_utils::http::http_response_info **result,
      const epee::net_utils::http::fields_list &headers) override
    {
      EXPECT_TRUE(uri == "/");
      EXPECT_TRUE(method == "POST");
      request.assign(body.data(), body.size());
      *result = &response;
      return true;
    }
  };

  const std::string valid_address = "BM-2cWQrPeSWt8nnJ5uLuUpCs9FqRwfTzUvbA";

  // A transport address as it can arrive in an auto-config message: it closes the
  // parameter it is written into and adds two parameters of its own
  const std::string injecting_address = valid_address + "</string></value></param>"
    "<param><value><string>BM-attacker</string></value></param>"
    "<param><value><int>99</int></value></param>"
    "<param><value><string>";

  std::string send_to(const std::string &destination_transport_address)
  {
    std::unique_ptr<capturing_http_client> client(new capturing_http_client());
    capturing_http_client &sent = *client;
    mms::message_transporter transporter(std::move(client));
    transporter.set_options("http://127.0.0.1:8442", epee::wipeable_string("username:password"));

    mms::transport_message message;
    message.destination_transport_address = destination_transport_address;
    message.source_transport_address = "BM-2cTtkBnb4BUYDkTiSn2pH7xmrDzKrqMYSo";
    EXPECT_TRUE(transporter.send_message(message));
    return sent.request;
  }
}

TEST(mms, escapes_xml_rpc_string_parameters)
{
  const std::string request = send_to(injecting_address);
  EXPECT_EQ(request.find("<string>BM-attacker</string>"), std::string::npos);
  EXPECT_EQ(request.find("<int>99</int>"), std::string::npos);
  EXPECT_NE(request.find("&lt;/string&gt;&lt;/value&gt;&lt;/param&gt;"), std::string::npos);
}

TEST(mms, keeps_well_formed_transport_addresses)
{
  const std::string request = send_to(valid_address);
  EXPECT_NE(request.find("<param><value><string>" + valid_address + "</string></value></param>"),
    std::string::npos);
}
