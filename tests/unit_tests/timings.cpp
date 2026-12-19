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

#include <fstream>
#include <iterator>

#include <boost/filesystem.hpp>
#include "gtest/gtest.h"
#include "common/timings.h"

namespace
{
  class timings : public testing::Test
  {
  protected:
    const boost::filesystem::path path =
        boost::filesystem::temp_directory_path() / boost::filesystem::unique_path();
    const std::string filename = path.string();

    void TearDown() override
    {
      boost::system::error_code ec;
      boost::filesystem::remove(path, ec);
    }

    std::string contents() const
    {
      std::ifstream input(filename);
      return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }
  };
}

TEST_F(timings, loads_legacy_and_csv_records)
{
  {
    std::ofstream output(filename, std::ios::binary);
    output << "legacy<1, 2>\t100 2 1 4 2.5 2 1 -0.5 0 1 2 3 4 5 6 7 8 9 4294967296\r\n"
           << "\r\n2024-05-21 : 18:00:00\r\n"
           << "benchmark,120,2,1,4,2.5,2,1,-0.5,0,1,2,3,4,5,6,7,8,9,10,\r\n"
           << "benchmark,110,2,1,4,2.5,2,1,-0.5,0,1,2,3,4,5,6,7,8,9,10,\r\n"
           << "benchmark,999,broken,1,4,2.5,2,1,-0.5,0,1,2,3,4,5,6,7,8,9,10,\r\n";
    ASSERT_TRUE(output.good());
  }

  TimingsDatabase database(filename);
  const auto *legacy = database.get_most_recent("legacy<1, 2>");
  ASSERT_NE(nullptr, legacy);
  EXPECT_EQ(100, legacy->t);
  EXPECT_EQ(2u, legacy->npoints);
  EXPECT_DOUBLE_EQ(-0.5, legacy->npskew);
  ASSERT_EQ(11u, legacy->deciles.size());
  EXPECT_EQ(UINT64_C(4294967296), legacy->deciles.back());

  const auto *csv = database.get_most_recent("benchmark");
  ASSERT_NE(nullptr, csv);
  EXPECT_EQ(120, csv->t);
  EXPECT_DOUBLE_EQ(2.5, csv->mean);
}

TEST_F(timings, appends_only_new_records)
{
  const TimingsDatabase::instance record{
    100, 2, 1, 4, 2.5, 2, 1, -0.5, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, UINT64_C(4294967296)}
  };
  const std::string fields = ",100,2,1.000000,4.000000,2.500000,2.000000,1.000000,"
                             "-0.500000,0,1,2,3,4,5,6,7,8,9,4294967296,\n";

  {
    TimingsDatabase database(filename);
    database.add("benchmark<1, 2>", record);
  }

  const std::string initial = contents();
  const auto initial_header_end = initial.find('\n', 1);
  ASSERT_NE(std::string::npos, initial_header_end);
  EXPECT_EQ("benchmark<1, 2>" + fields, initial.substr(initial_header_end + 1));

  {
    TimingsDatabase database(filename);
    const auto *previous = database.get_most_recent("benchmark<1, 2>");
    ASSERT_NE(nullptr, previous);
    EXPECT_EQ(record.deciles, previous->deciles);
  }
  EXPECT_EQ(initial, contents());

  {
    TimingsDatabase database(filename);
    database.add("new_benchmark", record);
  }

  const std::string updated = contents();
  ASSERT_GT(updated.size(), initial.size());
  EXPECT_EQ(initial, updated.substr(0, initial.size()));
  const std::string appended = updated.substr(initial.size());
  const auto appended_header_end = appended.find('\n', 1);
  ASSERT_NE(std::string::npos, appended_header_end);
  EXPECT_EQ("new_benchmark" + fields, appended.substr(appended_header_end + 1));
}
