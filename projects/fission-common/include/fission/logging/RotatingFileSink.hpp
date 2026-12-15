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
#ifndef FISSION_LOGGING_ROTATINGFILESINK_HPP
#define FISSION_LOGGING_ROTATINGFILESINK_HPP
#pragma once

#include <cstddef>
#include <ctime>
#include <limits>
#include <mutex>
#include <string_view>

#include <boost/filesystem/fstream.hpp>
#include <boost/filesystem/path.hpp>

#include "absl/base/log_severity.h"
#include "absl/log/log_entry.h"
#include "absl/log/log_sink.h"

// Writes every log message, with absl's full prefix, to a file. When the file
// would exceed max_file_bytes it is renamed to path.1 (path.1 to path.2 and
// so on) and a new one started, keeping at most max_files files in total. The
// defaults keep the newest 20-40 MB.
//
// Messages below min_severity, or VLOG messages above max_verbosity, are
// skipped. Plain LOG messages have no verbosity, so max_verbosity = 0
// excludes all VLOG messages.
//
// Does not register itself; pass it to absl::AddLogSink. Messages below
// WARNING are buffered until a later flush.
class RotatingFileSink : public absl::LogSink {
 public:
  struct Options {
    std::size_t max_file_bytes = std::size_t{20} * 1024 * 1024;
    int max_files = 2;
    absl::LogSeverityAtLeast min_severity = absl::LogSeverityAtLeast::kInfo;
    int max_verbosity = std::numeric_limits<int>::max();
  };

  explicit RotatingFileSink(boost::filesystem::path path);
  RotatingFileSink(boost::filesystem::path path, Options options);
  ~RotatingFileSink() override;

  RotatingFileSink(RotatingFileSink const&) = delete;
  RotatingFileSink& operator=(RotatingFileSink const&) = delete;

  // Called on whichever thread logged; must not log.
  void Send(absl::LogEntry const& entry) override;
  void Flush() override;

  boost::filesystem::path const& Path() const {
    return path_;
  }

  // False if the file couldn't be opened, in which case messages are
  // dropped. Check after constructing; the sink itself can't log.
  bool IsOpen() const;

 private:
  void Write(std::string_view text);
  void Open();
  void Rotate();
  boost::filesystem::path RotatedPath(int index) const;

  mutable std::mutex mutex_;
  boost::filesystem::path path_;
  Options options_;
  boost::filesystem::ofstream file_;
  std::size_t size_ = 0;
};

// Path for the log of a session started at start_time by process pid:
// dir/<prefix>-YYYYMMDD-HHMMSS-<pid>.log, using local time, so names sort by
// start time.
boost::filesystem::path SessionLogPath(
    boost::filesystem::path const& dir,
    std::string_view prefix,
    std::time_t start_time,
    long pid);

// SessionLogPath for the current process, starting now.
boost::filesystem::path SessionLogPath(
    boost::filesystem::path const& dir,
    std::string_view prefix);

// Removes all but the newest keep session logs in dir, including their
// rotated files. Files that can't be removed (another instance may still
// have them open) are skipped.
void RemoveOldSessionLogs(
    boost::filesystem::path const& dir,
    std::string_view prefix,
    int keep);

// Where an application should put its log files:
//   macOS: ~/Library/Logs/<app>
//   Windows: %LOCALAPPDATA%\<app>\Logs
//   Others: $XDG_STATE_HOME/<app>, or ~/.local/state/<app>
// Empty if the location can't be determined.
boost::filesystem::path DefaultLogDirectory(std::string_view app_name);

// Where a system-wide process, such as a daemon running as root, should put
// its log files:
//   macOS: /Library/Logs/<app>
//   Windows: %ProgramData%\<app>\Logs
//   Others: /var/log/<app>
// Empty if the location can't be determined.
boost::filesystem::path DefaultSystemLogDirectory(std::string_view app_name);

#endif // FISSION_LOGGING_ROTATINGFILESINK_HPP
