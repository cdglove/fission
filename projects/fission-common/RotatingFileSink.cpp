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
#include "fission/logging/RotatingFileSink.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#  include <process.h>
#else
#  include <unistd.h>
#endif

#include <boost/filesystem/directory.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/system/error_code.hpp>

#include "absl/base/log_severity.h"

RotatingFileSink::RotatingFileSink(boost::filesystem::path path)
    : RotatingFileSink(std::move(path), Options()) {
}

RotatingFileSink::RotatingFileSink(boost::filesystem::path path, Options options)
    : path_(std::move(path))
    , options_(options) {
  options_.max_files = std::max(options_.max_files, 1);
  Open();
}

RotatingFileSink::~RotatingFileSink() {
  Flush();
}

void RotatingFileSink::Send(absl::LogEntry const& entry) {
  if(entry.log_severity() < options_.min_severity ||
     entry.verbosity() > options_.max_verbosity) {
    return;
  }
  std::scoped_lock lock(mutex_);
  Write(entry.text_message_with_prefix_and_newline());
  if(entry.log_severity() >= absl::LogSeverity::kWarning) {
    file_.flush();
  }
}

bool RotatingFileSink::IsOpen() const {
  std::scoped_lock lock(mutex_);
  return file_.is_open();
}

void RotatingFileSink::Flush() {
  std::scoped_lock lock(mutex_);
  file_.flush();
}

void RotatingFileSink::Write(std::string_view text) {
  // Always write at least one message per file, however long.
  if(size_ > 0 && size_ + text.size() > options_.max_file_bytes) {
    Rotate();
  }
  if(!file_.is_open()) {
    // Nowhere to write, and logging the failure would recurse.
    return;
  }
  file_.write(text.data(), static_cast<std::streamsize>(text.size()));
  size_ += text.size();
}

void RotatingFileSink::Open() {
  boost::system::error_code ec;
  if(path_.has_parent_path()) {
    boost::filesystem::create_directories(path_.parent_path(), ec);
  }

  // Append, so restarting the app doesn't lose the previous run's log.
  file_.open(path_, std::ios::binary | std::ios::app);
  auto existing = boost::filesystem::file_size(path_, ec);
  size_ = ec ? 0 : static_cast<std::size_t>(existing);
}

void RotatingFileSink::Rotate() {
  file_.close();

  boost::system::error_code ec;
  if(options_.max_files == 1) {
    boost::filesystem::remove(path_, ec);
  }
  else {
    boost::filesystem::remove(RotatedPath(options_.max_files - 1), ec);
    for(int i = options_.max_files - 2; i >= 1; --i) {
      boost::filesystem::rename(RotatedPath(i), RotatedPath(i + 1), ec);
    }
    boost::filesystem::rename(path_, RotatedPath(1), ec);
  }

  Open();
}

boost::filesystem::path RotatingFileSink::RotatedPath(int index) const {
  auto rotated = path_;
  rotated += "." + std::to_string(index);
  return rotated;
}

namespace {
// Consumes count digits (or one or more if count is 0) from the front of s.
bool consume_digits(std::string_view& s, std::size_t count) {
  std::size_t n = 0;
  while(n < s.size() && s[n] >= '0' && s[n] <= '9') {
    ++n;
  }
  if(n == 0 || (count != 0 && n != count)) {
    return false;
  }
  s.remove_prefix(n);
  return true;
}

bool consume(std::string_view& s, std::string_view expected) {
  if(!s.starts_with(expected)) {
    return false;
  }
  s.remove_prefix(expected.size());
  return true;
}

// If rest (a file name after "<prefix>-") is "YYYYMMDD-HHMMSS-<pid>.log" with
// an optional ".N", returns the length of the part before any ".N".
std::optional<std::size_t> session_name(std::string_view rest) {
  auto s = rest;
  if(!consume_digits(s, 8) || !consume(s, "-") || !consume_digits(s, 6) ||
     !consume(s, "-") || !consume_digits(s, 0) || !consume(s, ".log")) {
    return std::nullopt;
  }
  auto length = rest.size() - s.size();
  if(!s.empty() && !(consume(s, ".") && consume_digits(s, 0) && s.empty())) {
    return std::nullopt;
  }
  return length;
}
} // namespace

boost::filesystem::path SessionLogPath(
    boost::filesystem::path const& dir,
    std::string_view prefix,
    std::time_t start_time,
    long pid) {
  std::tm local{};
#ifdef _WIN32
  localtime_s(&local, &start_time);
#else
  localtime_r(&start_time, &local);
#endif
  std::array<char, 32> stamp{};
  std::strftime(stamp.data(), stamp.size(), "%Y%m%d-%H%M%S", &local);

  std::string name(prefix);
  name += '-';
  name += stamp.data();
  name += '-';
  name += std::to_string(pid);
  name += ".log";
  return dir / name;
}

boost::filesystem::path SessionLogPath(
    boost::filesystem::path const& dir,
    std::string_view prefix) {
#ifdef _WIN32
  long pid = _getpid();
#else
  long pid = getpid();
#endif
  return SessionLogPath(dir, prefix, std::time(nullptr), pid);
}

void RemoveOldSessionLogs(
    boost::filesystem::path const& dir,
    std::string_view prefix,
    int keep) {
  // Session log name (without any .N rotation suffix) to its files.
  std::map<std::string, std::vector<boost::filesystem::path>, std::greater<>> sessions;

  std::string const start = std::string(prefix) + '-';
  boost::system::error_code ec;
  for(boost::filesystem::directory_iterator it(dir, ec), end; !ec && it != end;
      it.increment(ec)) {
    auto const name = it->path().filename().string();
    if(!name.starts_with(start)) {
      continue;
    }
    if(auto session = session_name(std::string_view(name).substr(start.size()))) {
      sessions[name.substr(0, start.size() + *session)].push_back(it->path());
    }
  }

  // Newest first because the names sort by start time.
  int index = 0;
  for(auto&& [session, files] : sessions) {
    if(index++ < keep) {
      continue;
    }
    for(auto&& file : files) {
      boost::filesystem::remove(file, ec);
    }
  }
}

namespace {
boost::filesystem::path env_path(char const* name) {
#ifdef _WIN32
  std::wstring wide_name(name, name + std::char_traits<char>::length(name));
  wchar_t const* value = _wgetenv(wide_name.c_str());
#else
  char const* value = std::getenv(name); // NOLINT(concurrency-mt-unsafe)
#endif
  if(!value || !*value) {
    return {};
  }
  return value;
}
} // namespace

boost::filesystem::path DefaultLogDirectory(std::string_view app_name) {
  std::string const app(app_name);
#ifdef _WIN32
  auto base = env_path("LOCALAPPDATA");
  return base.empty() ? base : base / app / "Logs";
#elifdef __APPLE__
  auto const home = env_path("HOME");
  return home.empty() ? home : home / "Library" / "Logs" / app;
#else
  auto state = env_path("XDG_STATE_HOME");
  if(!state.empty()) {
    return state / app;
  }
  auto home = env_path("HOME");
  return home.empty() ? home : home / ".local" / "state" / app;
#endif
}

boost::filesystem::path DefaultSystemLogDirectory(std::string_view app_name) {
  std::string const app(app_name);
#ifdef _WIN32
  auto base = env_path("ProgramData");
  return base.empty() ? base : base / app / "Logs";
#elifdef __APPLE__
  return boost::filesystem::path("/Library/Logs") / app;
#else
  return boost::filesystem::path("/var/log") / app;
#endif
}
