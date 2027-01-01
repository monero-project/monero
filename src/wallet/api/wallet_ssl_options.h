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

#pragma once

#include <string>

#include <boost/algorithm/string/predicate.hpp>

#include "net/net_parse_helpers.h"
#include "net/net_ssl.h"

namespace wallet_api
{
  //! The ssl options a wallet's daemon connection starts with.
  /*!
    A .onion or .i2p daemon authenticates the transport itself, so a TLS
    handshake there is wasted work - the wallet waits for a handshake that cannot
    succeed before falling back to cleartext. Those addresses get TLS disabled.
    Every other address keeps the autodetect behaviour `wallet2::init()` has
    always used, where TLS is tried first and a cleartext node falls back to
    cleartext, so no clearnet caller changes behaviour.

    \param daemon_address The daemon address as the caller supplied it, with or
      without a scheme and port.
    \return Options for the `ssl_options` argument of `wallet2::init()`.
  */
  inline epee::net_utils::ssl_options_t daemon_ssl_options(const std::string &daemon_address)
  {
    epee::net_utils::http::url_content parsed{};
    const bool parsed_ok = epee::net_utils::parse_url(daemon_address, parsed);
    const bool hidden_service = parsed_ok && !parsed.host.empty() &&
      (boost::algorithm::iends_with(parsed.host, ".onion") ||
       boost::algorithm::iends_with(parsed.host, ".i2p"));

    return epee::net_utils::ssl_options_t{
      hidden_service
        ? epee::net_utils::ssl_support_t::e_ssl_support_disabled
        : epee::net_utils::ssl_support_t::e_ssl_support_autodetect};
  }
}
