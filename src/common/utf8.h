// Copyright (c) 2019-2024, The Monero Project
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

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <stdexcept>

namespace tools
{
  // Decode one character from the UTF-8 string at ptr, which holds len bytes.
  // Returns the number of bytes the character occupies, or 0 if the bytes at
  // ptr are not a well formed UTF-8 sequence (bad continuation byte, overlong
  // encoding, UTF-16 surrogate half, or code point past U+10FFFF).
  inline size_t utf8decode(const char *ptr, size_t len, uint32_t &cp)
  {
    if (len == 0)
      return 0;

    const unsigned char *bytes = reinterpret_cast<const unsigned char*>(ptr);
    uint32_t c, lowest;
    size_t n;

    if ((bytes[0] & 0x80) == 0)
    {
      cp = bytes[0];
      return 1;
    }
    else if ((bytes[0] & 0xe0) == 0xc0)
    {
      c = bytes[0] & 0x1f;
      lowest = 0x80;
      n = 2;
    }
    else if ((bytes[0] & 0xf0) == 0xe0)
    {
      c = bytes[0] & 0xf;
      lowest = 0x800;
      n = 3;
    }
    else if ((bytes[0] & 0xf8) == 0xf0)
    {
      c = bytes[0] & 0x7;
      lowest = 0x10000;
      n = 4;
    }
    else
      return 0;

    if (len < n)
      return 0;
    for (size_t i = 1; i < n; ++i)
    {
      if ((bytes[i] & 0xc0) != 0x80)
        return 0;
      c = (c << 6) | (bytes[i] & 0x3f);
    }

    // a code point has exactly one encoding, and surrogate halves are not
    // characters, so anything else here is ill formed
    if (c < lowest || (c >= 0xd800 && c <= 0xdfff) || c > 0x10ffff)
      return 0;

    cp = c;
    return n;
  }

  // towlower takes a wint_t, which is not 32 bits everywhere (it is 16 on
  // MinGW), so leave the code points it cannot represent alone rather than
  // truncating them.
  inline uint32_t utf8tolower(uint32_t cp)
  {
    if (cp >= (uint32_t)WINT_MAX)
      return cp;
    return (uint32_t)std::towlower((wint_t)cp);
  }

  template<typename T, typename Transform>
  inline T utf8canonical(const T &s, Transform t = [](uint32_t c)->uint32_t { return c; })
  {
    T sc = "";
    size_t avail = s.size();
    const char *ptr = s.data();
    uint32_t cp = 0;
    int bytes = 1;
    char wbuf[8], *wptr;
    while (avail)
    {
      uint32_t decoded = 0;
      const size_t used = utf8decode(ptr, avail, decoded);
      if (used == 0)
        throw std::runtime_error("Invalid UTF-8");
      ptr += used;
      avail -= used;

      cp = t(decoded);
      if (cp <= 0x7f)
        bytes = 1;
      else if (cp <= 0x7ff)
        bytes = 2;
      else if (cp <= 0xffff)
        bytes = 3;
      else if (cp <= 0x10ffff)
        bytes = 4;
      else
        throw std::runtime_error("Invalid code point UTF-8 transformation");

      wptr = wbuf;
      switch (bytes)
      {
        case 1: *wptr++ = cp; break;
        case 2: *wptr++ = 0xc0 | (cp >> 6); *wptr++ = 0x80 | (cp & 0x3f); break;
        case 3: *wptr++ = 0xe0 | (cp >> 12); *wptr++ = 0x80 | ((cp >> 6) & 0x3f); *wptr++ = 0x80 | (cp & 0x3f); break;
        case 4: *wptr++ = 0xf0 | (cp >> 18); *wptr++ = 0x80 | ((cp >> 12) & 0x3f); *wptr++ = 0x80 | ((cp >> 6) & 0x3f); *wptr++ = 0x80 | (cp & 0x3f); break;
        default: throw std::runtime_error("Invalid UTF-8");
      }
      *wptr = 0;
      sc.append(wbuf, bytes);
      cp = 0;
      bytes = 1;
    }
    return sc;
  }
}
