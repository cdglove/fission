// Copyright (c) 2026 Christopher Glover.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
#include <boost/test/unit_test.hpp>

#include <ctime>
#include <fstream>
#include <iterator>
#include <string>

#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>

#include "absl/log/globals.h"
#include "absl/log/log.h"
#include "fission/logging/RotatingFileSink.hpp"

#ifndef _WIN32
#  include <unistd.h>
#endif

namespace {

struct TempDirFixture {
  boost::filesystem::path dir = boost::filesystem::temp_directory_path() /
                                boost::filesystem::unique_path(
                                    "fission-log-%%%%-%%%%");
  boost::filesystem::path log = dir / "logs" / "test.log";

  ~TempDirFixture() {
    boost::system::error_code ec;
    boost::filesystem::remove_all(dir, ec);
  }

  static std::string read(boost::filesystem::path const& p) {
    std::ifstream in(p.string(), std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  boost::filesystem::path rotated(int index) const {
    auto p = log;
    p += "." + std::to_string(index);
    return p;
  }

  static std::string message(int i) {
    // Long enough that two don't fit in a 200 byte file.
    return "message " + std::to_string(i) + " " + std::string(80, 'x');
  }
};

} // namespace

BOOST_AUTO_TEST_SUITE(rotating_file_sink)

BOOST_FIXTURE_TEST_CASE(creates_directories_and_writes_prefix, TempDirFixture) {
  {
    RotatingFileSink sink(log);
    LOG(INFO).ToSinkOnly(&sink) << "hello";
  }
  auto text = read(log);
  BOOST_TEST(text.find("hello\n") != std::string::npos);
  BOOST_TEST(
      text.find("test-fission-logging-RotatingFileSink.cpp:") != std::string::npos);
}

BOOST_FIXTURE_TEST_CASE(appends_to_existing_log, TempDirFixture) {
  boost::filesystem::create_directories(log.parent_path());
  // Binary, as the sink writes, so Windows doesn't write "\r\n".
  std::ofstream(log.string(), std::ios::binary) << "previous run\n";
  {
    RotatingFileSink sink(log);
    LOG(INFO).ToSinkOnly(&sink) << "this run";
  }
  auto text = read(log);
  BOOST_TEST(text.rfind("previous run\n", 0) == 0u);
  BOOST_TEST(text.find("this run") != std::string::npos);
}

BOOST_FIXTURE_TEST_CASE(warnings_are_flushed_immediately, TempDirFixture) {
  RotatingFileSink sink(log);
  LOG(WARNING).ToSinkOnly(&sink) << "careful";
  BOOST_TEST(read(log).find("careful") != std::string::npos);
}

BOOST_FIXTURE_TEST_CASE(rotates_and_keeps_max_files, TempDirFixture) {
  {
    RotatingFileSink sink(log, {.max_file_bytes = 200, .max_files = 3});
    for(int i = 0; i < 10; ++i) {
      LOG(INFO).ToSinkOnly(&sink) << message(i);
    }
  }
  BOOST_TEST(boost::filesystem::exists(log));
  BOOST_TEST(boost::filesystem::exists(rotated(1)));
  BOOST_TEST(boost::filesystem::exists(rotated(2)));
  BOOST_TEST(!boost::filesystem::exists(rotated(3)));

  // Newest in the log, then progressively older.
  BOOST_TEST(read(log).find(message(9)) != std::string::npos);
  BOOST_TEST(read(rotated(1)).find(message(8)) != std::string::npos);
  BOOST_TEST(read(rotated(2)).find(message(7)) != std::string::npos);
  for(auto const& p : {log, rotated(1), rotated(2)}) {
    BOOST_TEST(boost::filesystem::file_size(p) <= 200u);
  }
}

BOOST_FIXTURE_TEST_CASE(oversized_message_still_written, TempDirFixture) {
  {
    RotatingFileSink sink(log, {.max_file_bytes = 10, .max_files = 2});
    LOG(INFO).ToSinkOnly(&sink) << message(1);
    LOG(INFO).ToSinkOnly(&sink) << message(2);
  }
  BOOST_TEST(read(log).find(message(2)) != std::string::npos);
  BOOST_TEST(read(rotated(1)).find(message(1)) != std::string::npos);
}

BOOST_FIXTURE_TEST_CASE(single_file_starts_over, TempDirFixture) {
  {
    RotatingFileSink sink(log, {.max_file_bytes = 200, .max_files = 1});
    for(int i = 0; i < 5; ++i) {
      LOG(INFO).ToSinkOnly(&sink) << message(i);
    }
  }
  BOOST_TEST(!boost::filesystem::exists(rotated(1)));
  auto text = read(log);
  BOOST_TEST(text.find(message(4)) != std::string::npos);
  BOOST_TEST(text.find(message(0)) == std::string::npos);
}

BOOST_FIXTURE_TEST_CASE(max_verbosity_zero_skips_vlog, TempDirFixture) {
  // Otherwise VLOG(1) isn't emitted at all.
  absl::SetGlobalVLogLevel(1);
  {
    RotatingFileSink sink(log, {.max_verbosity = 0});
    LOG(INFO).ToSinkOnly(&sink) << "plain";
    VLOG(1).ToSinkOnly(&sink) << "verbose";
  }
  absl::SetGlobalVLogLevel(0);
  auto text = read(log);
  BOOST_TEST(text.find("plain") != std::string::npos);
  BOOST_TEST(text.find("verbose") == std::string::npos);
}

BOOST_FIXTURE_TEST_CASE(default_keeps_vlog, TempDirFixture) {
  absl::SetGlobalVLogLevel(1);
  {
    RotatingFileSink sink(log);
    VLOG(1).ToSinkOnly(&sink) << "verbose";
  }
  absl::SetGlobalVLogLevel(0);
  BOOST_TEST(read(log).find("verbose") != std::string::npos);
}

BOOST_FIXTURE_TEST_CASE(min_severity_skips_lower, TempDirFixture) {
  {
    RotatingFileSink sink(log, {.min_severity = absl::LogSeverityAtLeast::kWarning});
    LOG(INFO).ToSinkOnly(&sink) << "info";
    LOG(WARNING).ToSinkOnly(&sink) << "warning";
  }
  auto text = read(log);
  BOOST_TEST(text.find("info") == std::string::npos);
  BOOST_TEST(text.find("warning") != std::string::npos);
}

BOOST_FIXTURE_TEST_CASE(session_log_path_sorts_by_start_time, TempDirFixture) {
  std::tm tm{};
  tm.tm_year = 2026 - 1900;
  tm.tm_mon = 9;
  tm.tm_mday = 26;
  tm.tm_hour = 18;
  tm.tm_min = 30;
  tm.tm_sec = 12;
  tm.tm_isdst = -1;
  auto path = SessionLogPath(dir, "fission", std::mktime(&tm), 41237);
  BOOST_TEST(path.parent_path() == dir);
  BOOST_TEST(path.filename().string() == "fission-20261026-183012-41237.log");
}

BOOST_FIXTURE_TEST_CASE(remove_old_session_logs_keeps_newest, TempDirFixture) {
  boost::filesystem::create_directories(dir);
  auto const touch = [&](char const* name) {
    std::ofstream((dir / name).string()) << "x";
  };
  touch("fission-20261020-090000-1.log");
  touch("fission-20261020-090000-1.log.1");
  touch("fission-20261021-090000-2.log");
  touch("fission-20261022-090000-3.log");
  touch("fission-20261022-090000-3.log.1");
  touch("fission-20261023-090000-4.log");
  // Not session logs.
  touch("fission.log");
  touch("fission-notes.txt");
  touch("fission-daemon.log");
  touch("fission-daemon-verbose.log.1");
  touch("fission-20261020-090000-1.log.bak");
  touch("other-20261020-090000-1.log");

  RemoveOldSessionLogs(dir, "fission", 2);

  auto const exists = [&](char const* name) {
    return boost::filesystem::exists(dir / name);
  };
  BOOST_TEST(!exists("fission-20261020-090000-1.log"));
  BOOST_TEST(!exists("fission-20261020-090000-1.log.1"));
  BOOST_TEST(!exists("fission-20261021-090000-2.log"));
  BOOST_TEST(exists("fission-20261022-090000-3.log"));
  BOOST_TEST(exists("fission-20261022-090000-3.log.1"));
  BOOST_TEST(exists("fission-20261023-090000-4.log"));
  BOOST_TEST(exists("fission.log"));
  BOOST_TEST(exists("fission-notes.txt"));
  BOOST_TEST(exists("fission-daemon.log"));
  BOOST_TEST(exists("fission-daemon-verbose.log.1"));
  BOOST_TEST(exists("fission-20261020-090000-1.log.bak"));
  BOOST_TEST(exists("other-20261020-090000-1.log"));
}

BOOST_FIXTURE_TEST_CASE(remove_old_session_logs_missing_directory, TempDirFixture) {
  RemoveOldSessionLogs(dir / "missing", "fission", 2);
}

BOOST_FIXTURE_TEST_CASE(reports_whether_open, TempDirFixture) {
  RotatingFileSink sink(log);
  BOOST_TEST(sink.IsOpen());
}

#ifndef _WIN32
BOOST_FIXTURE_TEST_CASE(unwritable_directory_is_not_open, TempDirFixture) {
  if(geteuid() == 0) {
    return; // Root can write anywhere.
  }
  // Like a log directory created by root.
  auto const locked = dir / "locked";
  boost::filesystem::create_directories(locked);
  boost::filesystem::permissions(
      locked,
      boost::filesystem::perms::owner_read | boost::filesystem::perms::owner_exe);
  {
    RotatingFileSink sink(locked / "test.log");
    BOOST_TEST(!sink.IsOpen());
    // Dropped without crashing.
    LOG(INFO).ToSinkOnly(&sink) << "lost";
  }
  boost::filesystem::permissions(locked, boost::filesystem::perms::owner_all);
}
#endif

BOOST_AUTO_TEST_CASE(default_system_log_directory) {
  auto dir = DefaultSystemLogDirectory("Fission").generic_string();
#ifdef _WIN32
  BOOST_TEST(dir.ends_with("/Fission/Logs"));
#elif defined(__APPLE__)
  BOOST_TEST(dir == "/Library/Logs/Fission");
#else
  BOOST_TEST(dir == "/var/log/Fission");
#endif
}

BOOST_AUTO_TEST_CASE(default_log_directory) {
  auto const dir = DefaultLogDirectory("Fission").generic_string();
  BOOST_REQUIRE(!dir.empty());
#ifdef _WIN32
  BOOST_TEST(dir.ends_with("/Fission/Logs"));
#elif defined(__APPLE__)
  BOOST_TEST(dir.ends_with("/Library/Logs/Fission"));
#else
  BOOST_TEST(dir.ends_with("/Fission"));
#endif
}

BOOST_AUTO_TEST_SUITE_END()
