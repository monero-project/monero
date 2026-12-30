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

#pragma once

#include <algorithm>
#include <cstdint>

#include "cryptonote_basic/cryptonote_basic_impl.h"
#include "cryptonote_config.h"

namespace cryptonote::block_weight
{
  inline uint64_t next_median(uint8_t version, uint64_t short_term_median, uint64_t long_term_median)
  {
    if (version >= HF_VERSION_LONG_TERM_BLOCK_WEIGHT)
    {
      long_term_median = std::max<uint64_t>(long_term_median, CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5);
      const uint64_t floor = version >= HF_VERSION_2021_SCALING ? long_term_median : CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5;
      const uint64_t ceiling = CRYPTONOTE_SHORT_TERM_BLOCK_WEIGHT_SURGE_FACTOR * long_term_median;
      short_term_median = std::min(std::max(short_term_median, floor), ceiling);
    }
    return std::max<uint64_t>(get_min_block_weight(version), short_term_median);
  }

  inline uint64_t long_term_weight(uint8_t version, uint64_t block_weight, uint64_t long_term_median)
  {
    if (version < HF_VERSION_LONG_TERM_BLOCK_WEIGHT)
      return block_weight;

    long_term_median = std::max<uint64_t>(long_term_median, CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5);
    if (version >= HF_VERSION_2021_SCALING)
    {
      // The 2021 rules bound the weight between 1/1.7 and 1.7 times the effective long-term median.
      const uint64_t floor = long_term_median * 10 / 17;
      const uint64_t ceiling = long_term_median + long_term_median * 7 / 10;
      return std::min(std::max(block_weight, floor), ceiling);
    }
    return std::min(block_weight, long_term_median + long_term_median * 2 / 5);
  }
}
