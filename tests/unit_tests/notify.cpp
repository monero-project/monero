// Copyright (c) 2018-2024, The Monero Project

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
#include <sstream>
#include <cstdlib>
#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include "gtest/gtest.h"

#include <boost/filesystem.hpp>

#include "misc_language.h"
#include "string_tools.h"
#include "file_io_utils.h"
#include "common/notify.h"
#include "common/spawn.h"

TEST(notify, works)
{
#ifdef __GLIBC__
  mode_t prevmode = umask(077);
#endif
  const char *tmp = getenv("TEMP");
  if (!tmp)
    tmp = "/tmp";
  static const char *filename = "monero-notify-unit-test-XXXXXX";
  const size_t len = strlen(tmp) + 1 + strlen(filename);
  std::unique_ptr<char[]> name_template_(new char[len + 1]);
  char *name_template = name_template_.get();
  ASSERT_TRUE(name_template != NULL);
  snprintf(name_template, len + 1, "%s/%s", tmp, filename);
  int fd = mkstemp(name_template);
#ifdef __GLIBC__
  umask(prevmode);
#endif
  ASSERT_TRUE(fd >= 0);
  close(fd);

  const std::string spec = epee::string_tools::get_current_module_folder() + "/test_notifier"
#ifdef _WIN32
      + ".exe"
#endif
      + " " + name_template + " %s";

  tools::Notify notify(spec.c_str());
#ifndef _WIN32
  struct sigaction sigchld_before = {};
  ASSERT_EQ(0, sigaction(SIGCHLD, nullptr, &sigchld_before));
#endif
  notify.notify("%s", "1111111111111111111111111111111111111111111111111111111111111111", NULL);
#ifndef _WIN32
  struct sigaction sigchld_after = {};
  ASSERT_EQ(0, sigaction(SIGCHLD, nullptr, &sigchld_after));
  EXPECT_EQ(sigchld_before.sa_handler, sigchld_after.sa_handler);
#endif

  bool ok = false;
  for (int i = 0; i < 10; ++i)
  {
    epee::misc_utils::sleep_no_w(100);

    std::string s;
    if (epee::file_io_utils::load_file_to_string(name_template, s))
    {
      if (s == "1111111111111111111111111111111111111111111111111111111111111111")
      {
        ok = true;
        break;
      }
    }
  }
  boost::filesystem::remove(name_template);
  ASSERT_TRUE(ok);
}

#ifdef __linux__
TEST(notify, async_child_is_reaped)
{
  struct sigchld_guard
  {
    struct sigaction previous = {};
    bool active = false;

    sigchld_guard()
    {
      struct sigaction default_action = {};
      default_action.sa_handler = SIG_DFL;
      sigemptyset(&default_action.sa_mask);
      active = sigaction(SIGCHLD, nullptr, &previous) == 0 &&
          sigaction(SIGCHLD, &default_action, nullptr) == 0;
    }

    ~sigchld_guard()
    {
      if (active)
        sigaction(SIGCHLD, &previous, nullptr);
    }
  } restore_sigchld;

  ASSERT_TRUE(restore_sigchld.active);

  const boost::filesystem::path test_dir = boost::filesystem::temp_directory_path() /
      boost::filesystem::unique_path("monero-notify-reap-%%%%-%%%%-%%%%");
  ASSERT_TRUE(boost::filesystem::create_directories(test_dir));

  const boost::filesystem::path pid_file = test_dir / "child.pid";
  const boost::filesystem::path script = test_dir / "notify-child.sh";
  const std::string script_contents =
      "#!/bin/sh\n"
      "printf '%s\\n' \"$$\" > \"" + pid_file.string() + "\"\n"
      "exec /bin/sleep 2\n";
  ASSERT_TRUE(epee::file_io_utils::save_string_to_file(script.string(), script_contents));
  ASSERT_EQ(0, chmod(script.c_str(), 0700));

  ASSERT_EQ(0, tools::spawn(script.string().c_str(), {script.string()}, false));

  std::string pid_contents;
  bool pid_written = false;
  for (int i = 0; i < 100; ++i)
  {
    if (epee::file_io_utils::load_file_to_string(pid_file.string(), pid_contents))
    {
      pid_written = true;
      break;
    }
    epee::misc_utils::sleep_no_w(10);
  }
  ASSERT_TRUE(pid_written);

  char *end = nullptr;
  const long parsed_pid = std::strtol(pid_contents.c_str(), &end, 10);
  ASSERT_NE(pid_contents.c_str(), end);
  ASSERT_GT(parsed_pid, 0);
  const pid_t child_pid = static_cast<pid_t>(parsed_pid);

  pid_t observed_parent = -1;
  const boost::filesystem::path proc_status = boost::filesystem::path("/proc") /
      std::to_string(child_pid) / "status";
  for (int i = 0; i < 100 && observed_parent < 0; ++i)
  {
    std::ifstream status_file(proc_status.string());
    std::string line;
    while (std::getline(status_file, line))
    {
      if (line.compare(0, 5, "PPid:") == 0)
      {
        std::istringstream value(line.substr(5));
        value >> observed_parent;
        break;
      }
    }
    if (observed_parent < 0)
      epee::misc_utils::sleep_no_w(10);
  }
  ASSERT_EQ(getpid(), observed_parent)
      << "asynchronous command was orphaned instead of remaining a direct child";

  const boost::filesystem::path proc_entry = boost::filesystem::path("/proc") /
      std::to_string(child_pid);
  bool reaped = false;
  for (int i = 0; i < 500; ++i)
  {
    if (!boost::filesystem::exists(proc_entry))
    {
      reaped = true;
      break;
    }
    epee::misc_utils::sleep_no_w(10);
  }
  EXPECT_TRUE(reaped) << "asynchronous child remained in /proc after exiting";

  boost::filesystem::remove_all(test_dir);
}
#endif

#ifndef _WIN32
TEST(notify, exec_failure_exits_child)
{
  const boost::filesystem::path test_dir = boost::filesystem::temp_directory_path() /
      boost::filesystem::unique_path("monero-notify-unit-test-%%%%-%%%%-%%%%");
  ASSERT_TRUE(boost::filesystem::create_directory(test_dir));

  const boost::filesystem::path interpreter = test_dir / "missing-interpreter";
  const boost::filesystem::path script = test_dir / "script";
  const boost::filesystem::path child_returned = test_dir / "child-returned";
  ASSERT_TRUE(epee::file_io_utils::save_string_to_file(script.string(), "#!" + interpreter.string() + "\n"));
  ASSERT_EQ(chmod(script.c_str(), 0700), 0);

  void (*previous_sigchld_handler)(int) = signal(SIGCHLD, SIG_DFL);
  ASSERT_NE(previous_sigchld_handler, SIG_ERR);
  const pid_t parent_pid = getpid();
  const int result = tools::spawn(script.c_str(), {script.string()}, true);
  if (getpid() != parent_pid)
  {
    const int fd = open(child_returned.c_str(), O_CREAT | O_WRONLY, 0600);
    if (fd >= 0)
      close(fd);
    _exit(0);
  }

  EXPECT_EQ(result, EXIT_FAILURE);
  EXPECT_FALSE(boost::filesystem::exists(child_returned));
  EXPECT_NE(signal(SIGCHLD, previous_sigchld_handler), SIG_ERR);
  boost::filesystem::remove_all(test_dir);
}
#endif
