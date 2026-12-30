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

#include "license/monero_license.h"
#include "license/parse.h"
#include "misc_log_ex.h"

#include <gtest/gtest.h>
#include <string>
#include <string_view>

#undef MONERO_DEFAULT_LOG_CATEGORY
#define MONERO_DEFAULT_LOG_CATEGORY "unit_test.license"

TEST(license, monero_first)
{
    ASSERT_GE(monero_license_num(), 1);
    const monero_license_entry_t license_entry = monero_license_get(0);
    ASSERT_EQ("The Monero Project", std::string(license_entry.holder, license_entry.holder_len));
    ASSERT_EQ("https://github.com/monero-project/monero",
        std::string(license_entry.source_location, license_entry.source_location_len));
    const std::string license_text(license_entry.text, license_entry.text_len);
    ASSERT_NE(std::string::npos, license_text.find("All rights reserved"));
    ASSERT_NE(std::string::npos, license_text.find("POSSIBILITY OF SUCH DAMAGE."));
}

TEST(license, out_of_range)
{
    const auto entry = monero_license_get(monero_license_num());
    EXPECT_EQ(nullptr, entry.source_location);
    EXPECT_EQ(0u, entry.source_location_len);
    EXPECT_EQ(nullptr, entry.year);
    EXPECT_EQ(0u, entry.year_len);
    EXPECT_EQ(nullptr, entry.holder);
    EXPECT_EQ(0u, entry.holder_len);
    EXPECT_EQ(nullptr, entry.text);
    EXPECT_EQ(0u, entry.text_len);
}

TEST(license, more_than_32_entries)
{
    const std::string entry = "%%%%\r\nsource\r\n\r\nCopyright (c) 2005,2007 A B\r\n\r\ntext\r\n";
    std::string input;
    for (size_t i = 0; i < 32; ++i)
        input += entry;
    input += "%\nlast\nCopyright (c) unknown C\nfinal line";

    monero_license_entry_t entries[33];
    ASSERT_TRUE(monero_license::parse(input, entries));
    EXPECT_EQ("2005,2007", std::string_view(entries[0].year, entries[0].year_len));
    EXPECT_EQ("A B", std::string_view(entries[0].holder, entries[0].holder_len));
    EXPECT_EQ("text\r\n", std::string_view(entries[0].text, entries[0].text_len));
    EXPECT_EQ("last", std::string_view(entries[32].source_location, entries[32].source_location_len));
    EXPECT_EQ("final line", std::string_view(entries[32].text, entries[32].text_len));
}

TEST(license, malformed_catalog)
{
    const std::string valid = "%%%%\nsource\nCopyright (c) 2026 A\ntext\n";
    monero_license_entry_t entries[3];
    for (const char* invalid : {
        "%%%%\nsource\nCopyright (C) 2026 B\ntext\n",
        "%%%%\nsource\nCopyright (c) 2026\ntext with spaces\n",
        "%%%%\nsource\nCopyright (c)  B\ntext\n",
        "%%%%\nsource\nCopyright (c) 2026  \t\ntext\n",
        "%%%%\n \t\nCopyright (c) 2026 B\ntext\n",
        "%%%%\nsource\nCopyright (c) 2026 B\n \t\n",
        "%%%%\nsource\nCopyright (c) 2026 B\n"})
    {
        EXPECT_FALSE(monero_license::parse(valid + invalid + valid, entries)) << invalid;
    }
    EXPECT_FALSE(monero_license::parse(valid + valid, entries));
    EXPECT_FALSE(monero_license::parse(valid + valid + valid + valid, entries));
    EXPECT_FALSE(monero_license::parse(valid + valid + valid + "%%%%\n", entries));
    EXPECT_FALSE(monero_license::parse(valid + valid + valid + '\0', entries));
}

TEST(license, dump_all_short)
{
    const size_t n_licenses = monero_license_num();
    ASSERT_GT(n_licenses, 0u);
    for (size_t i = 0; i < n_licenses; ++i)
    {
        const monero_license_entry_t license_entry = monero_license_get(i);
        ASSERT_GT(license_entry.source_location_len, 0u);
        ASSERT_GT(license_entry.year_len, 0u);
        ASSERT_GT(license_entry.holder_len, 0u);
        ASSERT_GT(license_entry.text_len, 0u);
        const std::string year(license_entry.year, license_entry.year_len);
        const std::string holder(license_entry.holder, license_entry.holder_len);
        const std::string source_location(license_entry.source_location, license_entry.source_location_len);
        const std::string text(license_entry.text, license_entry.text_len);

        LOG_PRINT_L1("Copyright (c) " << year << " ~ " << holder << " ~ " << source_location);
        LOG_PRINT_L1("    " << text.substr(0, 160) << " ...");
        LOG_PRINT_L1("%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%");
    }
}
