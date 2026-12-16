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
#include "fsdb/RecordCollector.hpp" // IWYU pragma: associated

#include "CollectsPath.hpp"
#include "absl/log/log.h"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"

#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <cerrno>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace fsdb {
namespace {

struct DirCloser {
  void operator()(DIR* dir) const {
    ::closedir(dir);
  }
};

} // namespace

void RecordCollector::collect_path_impl(
    PathView path,
    Directory path_id,
    std::span<Path const> excluded_paths,
    detail::Executor& /*executor*/) {
  detail::Exclusions const excluded(excluded_paths);
  auto&& db = target_->target();
  bool const file_size = db.file_columns().has_size();
  bool const file_times = db.file_columns().has_created() ||
                          db.file_columns().has_modified() ||
                          db.file_columns().has_accessed();

  struct PendingDirectory {
    Directory id;
    // Ends with a separator.
    std::string path;
  };
  std::string root(detail::without_trailing_separators(path).string_view());
  if(root.empty() || root.back() != '/') {
    root.push_back('/');
  }

  // A scan stays on its root's volume, so it doesn't wander into /proc or
  // other mounts.
  struct stat root_stat{};
  if(::stat(root.c_str(), &root_stat) != 0) {
    LOG(INFO) << "Failed to read " << root << " ("
              << std::error_code(errno, std::generic_category()).message()
              << ")";
    return;
  }

  std::vector<PendingDirectory> pending;
  pending.push_back({.id = path_id, .path = std::move(root)});
  while(!pending.empty()) {
    PendingDirectory const current = std::move(pending.back());
    pending.pop_back();

    std::unique_ptr<DIR, DirCloser> const dir(::opendir(current.path.c_str()));
    if(!dir) {
      LOG(INFO) << "Failed to open " << current.path << " ("
                << std::error_code(errno, std::generic_category()).message()
                << ")";
      continue;
    }

    // POSIX guarantees readdir() is thread-safe on distinct DIR streams.
    while(dirent const* entry = ::readdir(dir.get())) { // NOLINT(concurrency-mt-unsafe)
      if(std::strcmp(entry->d_name, ".") == 0 ||
         std::strcmp(entry->d_name, "..") == 0) {
        continue;
      }

      bool is_directory = entry->d_type == DT_DIR;
      bool is_file = entry->d_type == DT_REG;
      bool const unknown = entry->d_type == DT_UNKNOWN;
      if(!is_directory && !is_file && !unknown) {
        continue;
      }

      std::string const entry_path = current.path + entry->d_name;
      struct stat s{};
      // Directories need their device, and files their size or times, if
      // the database has them. Some filesystems don't say what an entry is
      // without being asked.
      if(unknown || is_directory || file_size || file_times) {
        if(::lstat(entry_path.c_str(), &s) != 0) {
          continue;
        }
        if(unknown) {
          is_directory = S_ISDIR(s.st_mode);
          is_file = S_ISREG(s.st_mode);
        }
      }

      if(is_directory) {
        // Other volumes, and excluded directories, are neither recorded nor
        // read.
        if(s.st_dev != root_stat.st_dev ||
           (excluded.may_exclude(StringView(entry->d_name)) &&
            excluded.contains(entry_path))) {
          continue;
        }
        RecordProperties props(entry->d_name);
        if(db.directory_columns().has_created()) {
          props.created(s.st_ctime);
        }
        if(db.directory_columns().has_modified()) {
          props.modified(s.st_mtime);
        }
        if(db.directory_columns().has_accessed()) {
          props.accessed(s.st_atime);
        }
        auto const id = target_->add_directory_unordered(current.id, props);
        report_progress();
        pending.push_back({.id = id, .path = entry_path + '/'});
      }
      else if(is_file) {
        RecordProperties props(entry->d_name);
        if(file_size) {
          props.size(s.st_size);
        }
        if(db.file_columns().has_created()) {
          props.created(s.st_ctime);
        }
        if(db.file_columns().has_modified()) {
          props.modified(s.st_mtime);
        }
        if(db.file_columns().has_accessed()) {
          props.accessed(s.st_atime);
        }
        target_->add_file_unordered(current.id, props);
      }
    }
  }
}

bool RecordCollector::collects(
    PathView root,
    PathView path,
    std::span<Path const> excluded_paths) {
  struct stat root_stat{};
  if(::stat(Path(detail::without_trailing_separators(root)).c_str(), &root_stat) !=
     0) {
    return false;
  }
  // Directories on other volumes aren't recorded or descended into.
  auto is_type = [&](PathView at, bool directory, bool regular) {
    struct stat s{};
    if(::lstat(Path(at).c_str(), &s) != 0) {
      return false;
    }
    return (directory && S_ISDIR(s.st_mode) && s.st_dev == root_stat.st_dev) ||
           (regular && S_ISREG(s.st_mode));
  };
  return detail::collects_below(
      root,
      path,
      detail::Exclusions(excluded_paths),
      [&](PathView dir) { return is_type(dir, true, false); },
      [&](PathView record) { return is_type(record, true, true); });
}
} // namespace fsdb
