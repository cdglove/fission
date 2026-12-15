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
#include "fsdb/PathStat.hpp" // IWYU pragma: associated

#include <fcntl.h> // For AT_FDCWD, AT_STATX_DONT_SYNC
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h> // For statx on Linux

namespace fsdb {

struct PathStat::Storage {
  int mask = 0;
};

PathStat::PathStat(PathStatOptions const& options) {
  static_assert(sizeof(storage_) >= sizeof(Storage));

  int mask = 0;
  if(options.size()) {
    // The type too, because only regular files report a size, as on macOS.
    mask |= STATX_SIZE | STATX_TYPE;
  }
  if(options.created_date()) {
    mask |= STATX_BTIME; // BTIME = Birth time (Creation)
  }
  if(options.accessed_date()) {
    mask |= STATX_ATIME;
  }
  if(options.modified_date()) {
    mask |= STATX_MTIME;
  }
  Storage* storage = std::construct_at(get_storage());
  storage->mask = mask;
}

PathStat::~PathStat() {
  get_storage()->~Storage();
}

RecordProperties PathStat::stat(Path const& path) const {
  int mask = get_storage()->mask;

  RecordProperties props("");
  struct statx stx;
  // AT_FDCWD: look up relative to current dir (since we provide
  // absolute/relative path) AT_STATX_DONT_SYNC: lightweight, don't force a sync
  // with network filesystems
  if(statx(AT_FDCWD, path.c_str(), AT_STATX_DONT_SYNC | AT_SYMLINK_NOFOLLOW, mask, &stx) !=
     0) {
    return props;
  }

  // Directories, sockets and the like have no file size, even though
  // st_size is set for them.
  if((mask & STATX_SIZE) && (stx.stx_mask & STATX_SIZE) &&
     (stx.stx_mask & STATX_TYPE) && S_ISREG(stx.stx_mode)) {
    props.size(stx.stx_size);
  }

  if((mask & STATX_BTIME) && (stx.stx_mask & STATX_BTIME)) {
    props.created(stx.stx_btime.tv_sec);
  }
  else if(mask & STATX_BTIME) {
    // Fallback: Linux filesystems don't always support BTIME.
    // Usually, ctime is the closest proxy on older systems.
    props.created(stx.stx_ctime.tv_sec);
  }

  if((mask & STATX_MTIME) && (stx.stx_mask & STATX_MTIME)) {
    props.modified(stx.stx_mtime.tv_sec);
  }

  if((mask & STATX_ATIME) && (stx.stx_mask & STATX_ATIME)) {
    props.accessed(stx.stx_atime.tv_sec);
  }

  return props;
}
} // namespace fsdb