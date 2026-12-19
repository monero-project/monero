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

#include "rx-slow-hash-guard.h"

#include <cstdio>
#include <cstdlib>
#include <exception>

namespace {

template <typename F>
void call_randomx(F &&call) noexcept
{
  try
  {
    call();
  }
  catch (const std::exception &e)
  {
    std::fprintf(stderr, "RandomX error: %s\n", e.what());
    std::abort();
  }
  catch (...)
  {
    std::fputs("RandomX error\n", stderr);
    std::abort();
  }
}

} // anonymous namespace

void rx_randomx_init_cache(randomx_cache *cache, const void *key, size_t key_size)
{
  call_randomx([&] { randomx_init_cache(cache, key, key_size); });
}

void rx_randomx_vm_set_cache(randomx_vm *vm, randomx_cache *cache)
{
  call_randomx([&] { randomx_vm_set_cache(vm, cache); });
}

void rx_randomx_calculate_hash(randomx_vm *vm, const void *input, size_t input_size, void *output)
{
  call_randomx([&] { randomx_calculate_hash(vm, input, input_size, output); });
}
