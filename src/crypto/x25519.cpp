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

//paired header
#include "x25519.h"

//local headers
#include "crypto.h"
extern "C"
{
#include "crypto-ops.h"
}
#include "mx25519.h"

//third party headers

//standard headers

#undef MONERO_DEFAULT_LOG_CATEGORY
#define MONERO_DEFAULT_LOG_CATEGORY "crypto"

#include <type_traits>
#if defined(__cpp_lib_is_layout_compatible)
static_assert(std::is_layout_compatible_v<mx25519_pubkey, crypto::x25519_pubkey>);
static_assert(std::is_layout_compatible_v<mx25519_privkey, crypto::x25519_scalar>);
static_assert(std::is_layout_compatible_v<mx25519_privkey, crypto::x25519_secret_key>);
#endif
static_assert(sizeof(mx25519_pubkey) == sizeof(crypto::x25519_pubkey));
static_assert(sizeof(mx25519_privkey) == sizeof(crypto::x25519_scalar));
static_assert(sizeof(mx25519_privkey) == sizeof(crypto::x25519_secret_key));

namespace
{
const mx25519_impl *get_impl()
{
    static const mx25519_impl *impl = mx25519_select_impl(MX25519_TYPE_AUTO);
    return impl;
}
} //anonymous namespace

namespace crypto
{
//-------------------------------------------------------------------------------------------------------------------
x25519_secret_key x25519_secret_key_gen(bool scalar)
{
    x25519_secret_key privkey;
    do
    {
        rand(sizeof(privkey.data), privkey.data);
        if (scalar)
            sc_reduce32(privkey.data);
    } while (privkey == x25519_secret_key{});

    return privkey;
}
//-------------------------------------------------------------------------------------------------------------------
x25519_pubkey x25519_pubkey_gen()
{
    const x25519_secret_key privkey{x25519_secret_key_gen()};
    x25519_pubkey pubkey;
    x25519_scmul_base_unclamped(privkey, pubkey);

    return pubkey;
}
//-------------------------------------------------------------------------------------------------------------------
void x25519_scmul_base_unclamped(const x25519_scalar &scalar, x25519_pubkey &result_out)
{
    mx25519_scmul_base_unclamped(get_impl(),
        reinterpret_cast<mx25519_pubkey*>(&result_out),
        reinterpret_cast<const mx25519_privkey*>(&scalar));
}
//-------------------------------------------------------------------------------------------------------------------
void x25519_scmul_key_unclamped(const x25519_scalar &scalar, const x25519_pubkey &pubkey, x25519_pubkey &result_out)
{
    mx25519_scmul_key_unclamped(get_impl(),
        reinterpret_cast<mx25519_pubkey*>(&result_out),
        reinterpret_cast<const mx25519_privkey*>(&scalar),
        reinterpret_cast<const mx25519_pubkey*>(&pubkey));
}
//-------------------------------------------------------------------------------------------------------------------
} //namespace crypto
