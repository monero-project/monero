// Copyright (c) 2014-2026, The Monero Project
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

#include "wallet/api/wallet_ssl_options.h"

namespace
{
  epee::net_utils::ssl_support_t support_for(const std::string &address)
  {
    return wallet_api::daemon_ssl_options(address).support;
  }
}

TEST(wallet_api_ssl_options, hidden_service_daemons_disable_tls)
{
  // The transport authenticates on these networks, so a handshake cannot succeed.
  EXPECT_EQ(epee::net_utils::ssl_support_t::e_ssl_support_disabled, support_for("abcdefghijklmnop.onion:18081"));
  EXPECT_EQ(epee::net_utils::ssl_support_t::e_ssl_support_disabled, support_for("abcdefghijklmnop.onion"));
  EXPECT_EQ(epee::net_utils::ssl_support_t::e_ssl_support_disabled, support_for("http://abcdefghijklmnop.onion:18081"));
  EXPECT_EQ(epee::net_utils::ssl_support_t::e_ssl_support_disabled, support_for("xyz.b32.i2p:18081"));
  EXPECT_EQ(epee::net_utils::ssl_support_t::e_ssl_support_disabled, support_for("xyz.i2p"));
  EXPECT_EQ(epee::net_utils::ssl_support_t::e_ssl_support_disabled, support_for("ABCDEF.ONION:18081"));
}

TEST(wallet_api_ssl_options, clearnet_daemons_keep_autodetect)
{
  // Nothing here changes: autodetect tries TLS first and falls back to cleartext.
  for (const char *address : {
      "127.0.0.1:18081",
      "localhost:18081",
      "node.example.org:18081",
      "node.example.org",
      "https://node.example.org:18081",
      "http://127.0.0.1:18081",
      "",
    })
  {
    EXPECT_EQ(epee::net_utils::ssl_support_t::e_ssl_support_autodetect, support_for(address)) << "address: " << address;
  }
}

TEST(wallet_api_ssl_options, an_onion_in_the_path_is_not_a_hidden_service)
{
  // Only the host decides. A path or a query that mentions .onion must not turn
  // TLS off for a clearnet daemon.
  EXPECT_EQ(epee::net_utils::ssl_support_t::e_ssl_support_autodetect, support_for("https://node.example.org/onion"));
  EXPECT_EQ(epee::net_utils::ssl_support_t::e_ssl_support_autodetect, support_for("node.example.org:18081/onion"));
}
