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
#include "fsdb/RecordCollector.hpp"

#include "CollectsPath.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Path.hpp"

#include <absl/log/log.h>
#include <fts.h>
#include <sys/stat.h>
#include <unistd.h> // For AT_FDCWD (if using statx)
#include <cstdint>
#include <cstring> // For strcmp
#include <span>

#ifndef __APPLE__
#  include <fcntl.h>       // For AT_FDCWD, AT_STATX_DONT_SYNC
#  include <sys/syscall.h> // For statx on Linux
#endif

namespace fsdb {

void RecordCollector::collect_path_impl(
    PathView path,
    Directory path_id,
    std::span<Path const> excluded_paths,
    detail::Executor& /*executor*/) {
  detail::Exclusions const excluded(excluded_paths);
  std::vector<Directory> directory_stack;
  directory_stack.reserve(64);
  directory_stack.push_back(path_id);

  Path const root_path_string = path;

  // FTS requires a non-const char* array
  char* path_ptr = const_cast<char*>(root_path_string.c_str());
  std::array<char*, 2> paths = {path_ptr, nullptr};

  FTS* fts = fts_open(paths.data(), FTS_PHYSICAL | FTS_NOCHDIR | FTS_XDEV, nullptr);
  if(!fts) {
    return;
  }

  // Skip the root entry (it's the first result from fts_read), noting which
  // volume it's on so that directories on other volumes can be skipped.
  FTSENT* entry = fts_read(fts);
  if(entry == nullptr) {
    fts_close(fts);
    return;
  }
  dev_t const root_device = entry->fts_statp->st_dev;

#ifndef __APPLE__
  struct statx stx;
#endif

  auto const get_created_time = [&](FTSENT* ent) -> std::time_t {
#ifdef __APPLE__
    return ent->fts_statp->st_birthtime;
#else
    if(statx(
           AT_FDCWD,
           ent->fts_accpath,
           AT_STATX_DONT_SYNC | AT_SYMLINK_NOFOLLOW,
           STATX_BTIME,
           &stx) == 0 &&
       (stx.stx_mask & STATX_BTIME)) {
      return stx.stx_btime.tv_sec;
    }
    return ent->fts_statp->st_ctime;
#endif
  };

  while((entry = fts_read(fts))) {
    // Handle Errors
    if(entry->fts_info == FTS_ERR || entry->fts_info == FTS_DNR ||
       entry->fts_info == FTS_NS) {
      LOG(INFO) << "Enumerate error: " << entry->fts_path << " ("
                << entry->fts_errno << ")";
      continue;
    }

    // The stack holds the entry's ancestors, the root being at level 0.
    if(entry->fts_level >= 0 &&
       static_cast<std::size_t>(entry->fts_level) < directory_stack.size()) {
      directory_stack.resize(entry->fts_level);
    }

    if(entry->fts_info == FTS_D) {
      // Other volumes, and directories that are excluded, are neither
      // recorded nor read.
      if(entry->fts_statp->st_dev != root_device ||
         (excluded.may_exclude(StringView(entry->fts_name, entry->fts_namelen)) &&
          excluded.contains(StringView(entry->fts_path, entry->fts_pathlen)))) {
        fts_set(fts, entry, FTS_SKIP);
        continue;
      }
      Directory const parent = directory_stack.back();
      Directory const new_idx = target_->add_directory_unordered(
          parent,
          RecordProperties(StringView(entry->fts_name, entry->fts_namelen))
              .created(get_created_time(entry))
              .modified(entry->fts_statp->st_mtime)
              .accessed(entry->fts_statp->st_atime));
      report_progress();
      directory_stack.push_back(new_idx);
    }
    else if(entry->fts_info == FTS_F) {
      Directory const parent = directory_stack.back();
      target_->add_file_unordered(
          parent,
          RecordProperties(StringView(entry->fts_name, entry->fts_namelen))
              .size(static_cast<std::uint64_t>(entry->fts_statp->st_size))
              .created(get_created_time(entry))
              .modified(entry->fts_statp->st_mtime)
              .accessed(entry->fts_statp->st_atime));
    }
  }

  fts_close(fts);
}

// The scan doesn't follow symbolic links (FTS_PHYSICAL), so entries are
// classified with lstat as fts does: FTS_D is a directory and FTS_F a regular
// file. With FTS_XDEV it still visits a directory on another device but
// doesn't descend into it.
bool RecordCollector::collects(
    PathView root,
    PathView path,
    std::span<Path const> excluded_paths) {
  Path const root_path = root;
  struct stat root_stat{};
  if(lstat(root_path.c_str(), &root_stat) != 0) {
    return false;
  }

  // Directories on other volumes aren't recorded or descended into.
  auto const is_directory_here = [&](PathView dir) {
    struct stat s{};
    return lstat(Path(dir).c_str(), &s) == 0 && S_ISDIR(s.st_mode) &&
           s.st_dev == root_stat.st_dev;
  };
  return detail::collects_below(
      root,
      path,
      detail::Exclusions(excluded_paths),
      is_directory_here,
      [&](PathView record) {
        struct stat s{};
        return lstat(Path(record).c_str(), &s) == 0 &&
               (S_ISREG(s.st_mode) ||
                (S_ISDIR(s.st_mode) && s.st_dev == root_stat.st_dev));
      });
}
} // namespace fsdb
