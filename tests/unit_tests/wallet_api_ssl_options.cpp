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

#include "../../src/wallet/api/ssl_options.h"

#include <string>

#include "gtest/gtest.h"

namespace
{
using epee::net_utils::ssl_options_t;
using epee::net_utils::ssl_support_t;

ssl_support_t supportFor(const std::string &address, bool use_ssl)
{
    const ssl_options_t options = Monero::Utils::sslOptionsForDaemon(address, use_ssl);
    return options.support;
}
}

TEST(wallet_api_ssl_options, an_https_address_requires_tls_whatever_the_host_is)
{
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("https://node.example.com:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("https://127.0.0.1:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("https://node.example.com:18081/json_rpc", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("https://abcdefghijklmnop.onion:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("https://abcdefghijklmnop.i2p:18081", false));
}

TEST(wallet_api_ssl_options, the_scheme_is_matched_without_its_case)
{
    // parse_url keeps the scheme as it was typed, so "HTTPS" reaches the rule as
    // "HTTPS" and a case-sensitive comparison would miss the trigger.
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("HTTPS://node.example.com:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("Https://node.example.com:18081", false));
}

TEST(wallet_api_ssl_options, a_malformed_scheme_is_read_the_way_parse_url_reads_it)
{
    // One slash is not a scheme: parse_url gives no scheme and a host of "https".
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("https:/node.example.com:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("https:/abcdefghijklmnop.onion", false));
}

TEST(wallet_api_ssl_options, an_empty_address_keeps_autodetect)
{
    // wallet2 turns an empty address into http://localhost further down, and an
    // empty string is not a hidden service.
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("", true));
}

TEST(wallet_api_ssl_options, a_hidden_service_with_no_scheme_does_not_negotiate_tls)
{
    EXPECT_EQ(ssl_support_t::e_ssl_support_disabled, supportFor("abcdefghijklmnop.onion:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_disabled, supportFor("abcdefghijklmnop.i2p:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_disabled, supportFor("abcdefghijklmnop.onion", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_disabled, supportFor("ABCDEFGHIJKLMNOP.ONION:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_disabled, supportFor("abcdefghijklmnop.onion:18081/json_rpc", false));
}

TEST(wallet_api_ssl_options, use_ssl_requires_tls_wherever_it_is_set)
{
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("abcdefghijklmnop.onion:18081", true));
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("abcdefghijklmnop.i2p:18081", true));
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("node.example.com:18081", true));
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("http://node.example.com:18081", true));
}

TEST(wallet_api_ssl_options, everything_else_keeps_autodetect)
{
    // What every caller gets today, and what monero-gui relies on: it passes false
    // and connects to https daemons, which stay on autodetect because the address
    // states the scheme.
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("http://node.example.com:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("node.example.com:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("127.0.0.1:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("http://[::1]:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("[::1]:18081", false));
}

TEST(wallet_api_ssl_options, a_port_decides_nothing)
{
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("node.example.com:443", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("node.example.com:80", false));
}

TEST(wallet_api_ssl_options, an_ipv6_literal_is_a_host_like_any_other)
{
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("https://[::1]:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("[::1]:18081", false));
}

TEST(wallet_api_ssl_options, a_name_or_path_that_merely_contains_onion_is_not_a_hidden_service)
{
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("onion.example.com:18081", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("node.example.com:18081/onion", false));
    EXPECT_EQ(ssl_support_t::e_ssl_support_autodetect, supportFor("notonion:18081", false));
    // https:// wins on the scheme row for any host, path included.
    EXPECT_EQ(ssl_support_t::e_ssl_support_enabled, supportFor("https://example.com/onion", false));
}

TEST(wallet_api_ssl_options, verification_follows_the_support_mode)
{
    // Built from the support mode rather than set by hand: system_ca for enabled
    // and autodetect, none for disabled.
    EXPECT_EQ(epee::net_utils::ssl_verification_t::system_ca,
              Monero::Utils::sslOptionsForDaemon("https://node.example.com:18081", false).verification);
    EXPECT_EQ(epee::net_utils::ssl_verification_t::system_ca,
              Monero::Utils::sslOptionsForDaemon("node.example.com:18081", false).verification);
    EXPECT_EQ(epee::net_utils::ssl_verification_t::none,
              Monero::Utils::sslOptionsForDaemon("abcdefghijklmnop.onion:18081", false).verification);
}
