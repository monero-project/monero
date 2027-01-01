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

#include "ssl_options.h"

#include <algorithm>
#include <cctype>

#include "net/net_parse_helpers.h"

namespace Monero {
namespace Utils {

namespace {

std::string lowercased(const std::string &value)
{
    std::string lowered = value;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lowered;
}

bool endsWith(const std::string &value, const std::string &suffix)
{
    return value.size() > suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

//! True when a parsed host is a Tor or I2P hidden service.
//!
//! The test is on the suffix of the host parse_url produced, not on the address
//! string: onion.example.com is an ordinary name and a path that happens to end
//! in /onion is not a host at all.
bool isHiddenServiceHost(const std::string &host)
{
    const std::string lowered = lowercased(host);
    return endsWith(lowered, ".onion") || endsWith(lowered, ".i2p");
}

} // namespace

epee::net_utils::ssl_options_t sslOptionsForDaemon(const std::string &daemon_address, bool use_ssl)
{
    // An empty address is not a hidden service and states no scheme. wallet2 turns
    // it into http://localhost further down, so the answer here is the one every
    // caller gets today unless the caller asked for TLS: use_ssl still decides.
    if (daemon_address.empty())
        return epee::net_utils::ssl_options_t{use_ssl
            ? epee::net_utils::ssl_support_t::e_ssl_support_enabled
            : epee::net_utils::ssl_support_t::e_ssl_support_autodetect};

    // parse_url keeps the scheme as it was typed, so "HTTPS://" arrives here as
    // "HTTPS" and a case-sensitive comparison would miss it. It also decides what
    // the host is: "https:/node.example.com", with one slash, parses as no scheme
    // and a host of "https", and nothing here should read the string itself and
    // guess otherwise.
    epee::net_utils::http::url_content parsed{};
    if (!epee::net_utils::parse_url(daemon_address, parsed))
        return epee::net_utils::ssl_options_t{epee::net_utils::ssl_support_t::e_ssl_support_autodetect};

    const std::string scheme = lowercased(parsed.schema);

    // An address that says https:// means TLS, whatever the host is: a hidden
    // service can present a certificate, and requiring TLS is what the address
    // asked for. Autodetect would negotiate TLS and reconnect without it when the
    // handshake fails, so an https:// address would not be an https:// address.
    if (scheme == "https")
        return epee::net_utils::ssl_options_t{epee::net_utils::ssl_support_t::e_ssl_support_enabled};

    // No scheme and a hidden service: the transport already authenticates the peer
    // and speaks no TLS, and autodetect would attempt a handshake first and open a
    // second circuit when it fails. A caller that asks for SSL is honoured below.
    // A port decides nothing here: host:443 with no scheme is still autodetect.
    if (scheme.empty() && !use_ssl && isHiddenServiceHost(parsed.host))
        return epee::net_utils::ssl_options_t{epee::net_utils::ssl_support_t::e_ssl_support_disabled};

    // Everything else, including an http:// address and a clearnet address with no
    // scheme: autodetect unless the caller asks for TLS. This is what every
    // existing caller gets today, and what monero-gui relies on when it passes
    // false against an https daemon.
    if (use_ssl)
        return epee::net_utils::ssl_options_t{epee::net_utils::ssl_support_t::e_ssl_support_enabled};

    return epee::net_utils::ssl_options_t{epee::net_utils::ssl_support_t::e_ssl_support_autodetect};
}

} // namespace Utils
} // namespace Monero
