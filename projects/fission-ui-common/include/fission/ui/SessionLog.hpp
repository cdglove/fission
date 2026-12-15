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
#ifndef FISSION_UI_SESSIONLOG_HPP
#define FISSION_UI_SESSIONLOG_HPP
#pragma once

#include <memory>
#include <string>

#include <boost/filesystem/path.hpp>

class RotatingFileSink;

namespace fission::ui {

// Sets up absl logging and a rotating per-session log file for the lifetime of
// the application. Unregisters the file sink on destruction.
class SessionLog {
 public:
  explicit SessionLog(bool verbose);
  ~SessionLog();

  SessionLog(SessionLog const&) = delete;
  SessionLog& operator=(SessionLog const&) = delete;

  // Non-empty if the log file couldn't be opened (to be logged once the UI log
  // window exists).
  std::string const& error() const {
    return error_;
  }

 private:
  std::unique_ptr<RotatingFileSink> log_file_;
  std::string error_;
};

// Returns the platform-appropriate writable path for fission.db, creating its
// parent directory if needed.
std::string DefaultDatabasePath();

// Returns the platform-appropriate directory for UI session logs.
boost::filesystem::path LogDirectory();

// Returns the platform-appropriate directory for system daemon logs.
boost::filesystem::path DaemonLogDirectory();

} // namespace fission::ui

#endif // FISSION_UI_SESSIONLOG_HPP
