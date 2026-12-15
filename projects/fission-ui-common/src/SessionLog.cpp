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
#include "fission/ui/SessionLog.hpp"

#include <cstdlib>
#include <filesystem>

#ifdef _WIN32
#  include <windows.h>
#  include <knownfolders.h>
#  include <shlobj.h>
#endif

#include "absl/log/globals.h"
#include "absl/log/initialize.h"
#include "absl/log/log.h"
#include "absl/log/log_sink_registry.h"
#include "fission/logging/RotatingFileSink.hpp"

namespace fission::ui {

namespace {
constexpr int kLogSessions = 5;
} // namespace

SessionLog::SessionLog(bool verbose) {
  absl::InitializeLog();
  absl::SetGlobalVLogLevel(verbose ? 1 : 0);

  auto const log_dir = DefaultLogDirectory("Fission");
  if(log_dir.empty()) {
    LOG(WARNING) << "Couldn't determine a log directory; not logging to a "
                    "file.";
    return;
  }
  RemoveOldSessionLogs(log_dir, "fission", kLogSessions - 1);
  log_file_ = std::make_unique<RotatingFileSink>(
      SessionLogPath(log_dir, "fission"));
  if(!log_file_->IsOpen()) {
    error_ = "Couldn't open log file " + log_file_->Path().string() +
             "; not logging to a file.";
    log_file_.reset();
    return;
  }
  absl::AddLogSink(log_file_.get());
  LOG(INFO) << "Logging to " << log_file_->Path().string()
            << (verbose ? " (verbose)" : "");
}

SessionLog::~SessionLog() {
  if(log_file_) {
    absl::RemoveLogSink(log_file_.get());
    log_file_.reset();
  }
}

boost::filesystem::path LogDirectory() {
  return DefaultLogDirectory("Fission");
}

boost::filesystem::path DaemonLogDirectory() {
  return DefaultSystemLogDirectory("Fission");
}

#ifndef __APPLE__
std::string DefaultDatabasePath() {
#  ifdef _WIN32
  PWSTR local_app_data = nullptr;
  if(SUCCEEDED(
         SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app_data)) &&
     local_app_data) {
    std::filesystem::path dir = std::filesystem::path(local_app_data) /
                                L"Fission";
    CoTaskMemFree(local_app_data);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if(!ec) {
      std::wstring const w = (dir / L"fission.db").wstring();
      int const needed = WideCharToMultiByte(
          CP_UTF8,
          0,
          w.data(),
          static_cast<int>(w.size()),
          nullptr,
          0,
          nullptr,
          nullptr);
      if(needed > 0) {
        std::string utf8(static_cast<std::size_t>(needed), '\0');
        WideCharToMultiByte(
            CP_UTF8,
            0,
            w.data(),
            static_cast<int>(w.size()),
            utf8.data(),
            needed,
            nullptr,
            nullptr);
        return utf8;
      }
    }
  }
#  else
  std::filesystem::path base;
  if(char const* xdg = std::getenv("XDG_DATA_HOME"); xdg && xdg[0] != '\0') {
    base = xdg;
  }
  else if(char const* home = std::getenv("HOME"); home && home[0] != '\0') {
    base = std::filesystem::path(home) / ".local" / "share";
  }
  if(!base.empty()) {
    std::filesystem::path dir = base / "Fission";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if(!ec) {
      return (dir / "fission.db").string();
    }
  }
#  endif
  return "fission.db";
}
#endif

} // namespace fission::ui
