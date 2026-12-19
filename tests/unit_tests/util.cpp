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

#include <boost/filesystem.hpp>
#include <iterator>
#include <string>

#ifndef _WIN32
  #include <sys/stat.h>
#endif

#include "common/util.h"
#include "file_io_utils.h"

namespace
{
  struct temp_dir
  {
    const boost::filesystem::path path = boost::filesystem::temp_directory_path() /
      boost::filesystem::unique_path("util_test-%%%%-%%%%-%%%%-%%%%");

    temp_dir() { boost::filesystem::create_directories(path); }
    ~temp_dir()
    {
      boost::system::error_code ec;
      boost::filesystem::remove_all(path, ec);
    }
  };

  std::size_t entry_count(const boost::filesystem::path& dir)
  {
    return std::size_t(std::distance(boost::filesystem::directory_iterator{dir}, boost::filesystem::directory_iterator{}));
  }

#ifndef _WIN32
  boost::filesystem::perms file_perms(const boost::filesystem::path& path)
  {
    return boost::filesystem::status(path).permissions() & boost::filesystem::perms::all_all;
  }

  constexpr boost::filesystem::perms owner_read_write =
    boost::filesystem::perms::owner_read | boost::filesystem::perms::owner_write;
#endif
}

TEST(save_private_file, writes_owner_only_file)
{
  const temp_dir dir;
  const boost::filesystem::path file = dir.path / "key";
  ASSERT_FALSE(tools::save_private_file(file.string(), "secret"));

  std::string loaded;
  ASSERT_TRUE(epee::file_io_utils::load_file_to_string(file.string(), loaded));
  EXPECT_EQ("secret", loaded);
  EXPECT_EQ(1u, entry_count(dir.path)); // no temporary file left behind
#ifndef _WIN32
  EXPECT_EQ(owner_read_write, file_perms(file));
#endif
}

TEST(save_private_file, replaces_existing_file)
{
  const temp_dir dir;
  const boost::filesystem::path file = dir.path / "key";
  ASSERT_TRUE(epee::file_io_utils::save_string_to_file(file.string(), "old secret, longer"));
#ifndef _WIN32
  boost::filesystem::permissions(file, owner_read_write | boost::filesystem::perms::group_read | boost::filesystem::perms::others_read);
#endif
  ASSERT_FALSE(tools::save_private_file(file.string(), "new"));

  std::string loaded;
  ASSERT_TRUE(epee::file_io_utils::load_file_to_string(file.string(), loaded));
  EXPECT_EQ("new", loaded);
  EXPECT_EQ(1u, entry_count(dir.path));
#ifndef _WIN32
  EXPECT_EQ(owner_read_write, file_perms(file));
#endif
}

#ifndef _WIN32
TEST(save_private_file, ignores_umask)
{
  const temp_dir dir;
  const boost::filesystem::path file = dir.path / "key";
  const mode_t old_umask = umask(0277);
  const std::error_code ec = tools::save_private_file(file.string(), "secret");
  umask(old_umask);
  ASSERT_FALSE(ec) << ec.message();
  EXPECT_EQ(owner_read_write, file_perms(file));
}
#endif

TEST(save_private_file, fails_in_missing_directory)
{
  const temp_dir dir;
  EXPECT_TRUE(tools::save_private_file((dir.path / "missing" / "key").string(), "secret"));
  EXPECT_EQ(0u, entry_count(dir.path));
}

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
