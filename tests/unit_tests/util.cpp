// Copyright (c) 2023-2024, The Monero Project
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

#include <string>
#include <utility>
#include <vector>

#include "common/util.h"
#include "common/utf8.h"

TEST(LocalAddress, localhost) { ASSERT_TRUE(tools::is_local_address("localhost")); }
TEST(LocalAddress, localhost_port) { ASSERT_TRUE(tools::is_local_address("localhost:18081")); }
TEST(LocalAddress, localhost_suffix) { ASSERT_TRUE(tools::is_local_address("test.localhost")); }
TEST(LocalAddress, loopback) { ASSERT_TRUE(tools::is_local_address("127.0.0.1")); }
TEST(LocalAddress, loopback_port) { ASSERT_TRUE(tools::is_local_address("127.0.0.1:18081")); }
TEST(LocalAddress, loopback_protocol) { ASSERT_TRUE(tools::is_local_address("http://127.0.0.1")); }
TEST(LocalAddress, loopback_hi) { ASSERT_TRUE(tools::is_local_address("127.255.255.255")); }
TEST(LocalAddress, loopback_lo) { ASSERT_TRUE(tools::is_local_address("127.0.0.0")); }
TEST(LocalAddress, loopback_ipv6) { ASSERT_TRUE(tools::is_local_address("[0:0:0:0:0:0:0:1]")); }

TEST(LocalAddress, onion) { ASSERT_FALSE(tools::is_local_address("vww6ybal4bd7szmgncyruucpgfkqahzddi37ktceo3ah7ngmcopnpyyd.onion")); }
TEST(LocalAddress, i2p) { ASSERT_FALSE(tools::is_local_address("xmrto2bturnore26xmrto2bturnore26xmrto2bturnore26xmr2.b32.i2p")); }
TEST(LocalAddress, valid_ip) { ASSERT_FALSE(tools::is_local_address("1.2.3.4")); }
TEST(LocalAddress, valid_ipv6) { ASSERT_FALSE(tools::is_local_address("[0:0:0:0:0:0:0:2]")); }
TEST(LocalAddress, valid_domain) { ASSERT_FALSE(tools::is_local_address("getmonero.org")); }
TEST(LocalAddress, local_prefix) { ASSERT_FALSE(tools::is_local_address("localhost.com")); }
TEST(LocalAddress, invalid) { ASSERT_FALSE(tools::is_local_address("test")); }
TEST(LocalAddress, empty) { ASSERT_FALSE(tools::is_local_address("")); }

namespace
{
  bool is_well_formed_utf8(const std::string &s)
  {
    size_t pos = 0;
    while (pos < s.size())
    {
      uint32_t cp = 0;
      const size_t used = tools::utf8decode(s.data() + pos, s.size() - pos, cp);
      if (used == 0)
        return false;
      pos += used;
    }
    return true;
  }

  std::string canonical(const std::string &s)
  {
    return tools::utf8canonical(s, [](uint32_t c)->uint32_t { return c; });
  }
}

TEST(utf8, decode_ascii)
{
  uint32_t cp = 0;
  ASSERT_EQ(1u, tools::utf8decode("a", 1, cp));
  ASSERT_EQ(0x61u, cp);
}

TEST(utf8, decode_multibyte)
{
  uint32_t cp = 0;
  ASSERT_EQ(2u, tools::utf8decode("\xc3\xa9", 2, cp));
  ASSERT_EQ(0xe9u, cp);
  ASSERT_EQ(3u, tools::utf8decode("\xe2\x82\xac", 3, cp));
  ASSERT_EQ(0x20acu, cp);
  ASSERT_EQ(4u, tools::utf8decode("\xf0\x9f\x98\x80", 4, cp));
  ASSERT_EQ(0x1f600u, cp);
}

TEST(utf8, decode_empty)
{
  uint32_t cp = 0;
  ASSERT_EQ(0u, tools::utf8decode("", 0, cp));
}

TEST(utf8, decode_truncated)
{
  uint32_t cp = 0;
  ASSERT_EQ(0u, tools::utf8decode("\xc3", 1, cp));
  ASSERT_EQ(0u, tools::utf8decode("\xe2\x82", 2, cp));
  ASSERT_EQ(0u, tools::utf8decode("\xf0\x9f\x98", 3, cp));
}

TEST(utf8, decode_rejects_bad_continuation)
{
  uint32_t cp = 0;
  ASSERT_EQ(0u, tools::utf8decode("\xc2\x41", 2, cp));
  ASSERT_EQ(0u, tools::utf8decode("\xe0\x61\x62", 3, cp));
  ASSERT_EQ(0u, tools::utf8decode("\xf0\x41\x42\x43", 4, cp));
}

TEST(utf8, decode_rejects_overlong)
{
  uint32_t cp = 0;
  ASSERT_EQ(0u, tools::utf8decode("\xc0\x80", 2, cp));            // U+0000
  ASSERT_EQ(0u, tools::utf8decode("\xc1\xbc", 2, cp));            // U+003C
  ASSERT_EQ(0u, tools::utf8decode("\xe0\x80\xaf", 3, cp));        // U+002F
  ASSERT_EQ(0u, tools::utf8decode("\xf0\x80\x80\xa0", 4, cp));    // U+0020
}

TEST(utf8, decode_rejects_surrogates)
{
  uint32_t cp = 0;
  ASSERT_EQ(0u, tools::utf8decode("\xed\xa0\x80", 3, cp));        // U+D800
  ASSERT_EQ(0u, tools::utf8decode("\xed\xbf\xbf", 3, cp));        // U+DFFF
}

TEST(utf8, decode_rejects_out_of_range)
{
  uint32_t cp = 0;
  ASSERT_EQ(0u, tools::utf8decode("\xf4\x90\x80\x80", 4, cp));    // U+110000
  ASSERT_EQ(0u, tools::utf8decode("\xf8\x80\x80\x80\x80", 5, cp));
  ASSERT_EQ(0u, tools::utf8decode("\xff", 1, cp));
  ASSERT_EQ(0u, tools::utf8decode("\x80", 1, cp));                 // lone continuation byte
}

TEST(utf8, canonical_keeps_valid)
{
  ASSERT_EQ(std::string("ab"), canonical("ab"));
  ASSERT_EQ(std::string("\xc3\xa9"), canonical("\xc3\xa9"));
  ASSERT_EQ(std::string("\xe2\x82\xac"), canonical("\xe2\x82\xac"));
  ASSERT_EQ(std::string("\xf0\x9f\x98\x80"), canonical("\xf0\x9f\x98\x80"));
}

TEST(utf8, canonical_transform_keeps_code_point_wide)
{
  // the code point used to go through a wint_t, which is 16 bits on some
  // platforms, so U+1F600 came out of the transform as U+F600
  const std::string in("\xf0\x9f\x98\x80");
  const std::string out = tools::utf8canonical(in, [](uint32_t c)->uint32_t { return c == 0x1f600 ? 0x1f601 : c; });
  ASSERT_EQ(std::string("\xf0\x9f\x98\x81"), out);
}

TEST(utf8, split_string_by_width_keeps_supplementary_plane)
{
  const std::string in("\xf0\x9f\x98\x80");
  const std::vector<std::pair<std::string, size_t>> lines = tools::split_string_by_width(in, 80);
  ASSERT_EQ(1u, lines.size());
  ASSERT_EQ(in, lines[0].first);
}

TEST(utf8, canonical_rejects_ill_formed)
{
  // an overlong encoding used to be accepted and silently folded into the
  // character it spells, and a surrogate half was copied straight through
  ASSERT_THROW(canonical(std::string("\xc0\x80", 2)), std::runtime_error);
  ASSERT_THROW(canonical("\xc0\xbc"), std::runtime_error);
  ASSERT_THROW(canonical("\xed\xa0\x80"), std::runtime_error);
  // these bytes used to be eaten as continuation bytes, yielding a different
  // character and dropping the ascii that followed
  ASSERT_THROW(canonical("\xe0\x61\x62"), std::runtime_error);
  ASSERT_THROW(canonical("\xc2\x41"), std::runtime_error);
}

TEST(utf8, canonical_output_is_well_formed)
{
  static const char *const valid[] = {"ab", "\xc3\xa9", "\xe2\x82\xac", "a\xe2\x82\xac" "b"};
  for (const char *s: valid)
  {
    const std::string out = canonical(s);
    ASSERT_TRUE(is_well_formed_utf8(out)) << "input " << s;
  }
}

TEST(utf8, split_string_by_width_leaves_ill_formed_alone)
{
  // these bytes used to be decoded as one character and rewritten as e0 a1 a2
  const std::string bad("\xe0\x61\x62");
  const std::vector<std::pair<std::string, size_t>> lines = tools::split_string_by_width(bad, 80);
  ASSERT_EQ(1u, lines.size());
  ASSERT_EQ(bad, lines[0].first);
}
