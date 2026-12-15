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
#ifdef _WIN32
#  define NOMINMAX            1
#  define WIN32_LEAN_AND_MEAN 1
#endif

#include "fsdb/RecordCollector.hpp" // IWYU pragma: associated

#include <chrono>
#include <filesystem>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "CollectsPath.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"

#ifdef _WIN32
#  include <windows.h>
#elif __APPLE__
#  include <sys/stat.h>
#else
// Linux specific for statx (Kernel 4.11+)
#  include <fcntl.h>
#  include <linux/stat.h>
#  include <sys/stat.h>
#  include <sys/syscall.h>
#  include <unistd.h>
#endif

namespace fsdb {
namespace {
inline std::time_t ft_t_to_time_t(std::filesystem::file_time_type tp) {
  auto syst = time_point_cast<std::chrono::system_clock::duration>(
      tp - std::filesystem::file_time_type::clock::now() +
      std::chrono::system_clock::now());
  return std::chrono::system_clock::to_time_t(syst);
}

std::time_t get_last_access_time(const std::filesystem::path& p) {
  if(!std::filesystem::exists(p)) {
    return 0;
  }

#ifdef _WIN32
  // Windows Implementation
  WIN32_FILE_ATTRIBUTE_DATA fad;
  if(GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fad)) {
    // Convert FILETIME to std::time_t
    ULARGE_INTEGER ull;
    ull.LowPart = fad.ftLastAccessTime.dwLowDateTime;
    ull.HighPart = fad.ftLastAccessTime.dwHighDateTime;
    return (std::time_t)(ull.QuadPart / 10000000ULL - 11644473600ULL);
  }
#else
  // UNIX & macOS Implementation (POSIX)
  struct stat st;
  if(stat(p.string().c_str(), &st) == 0) {
    return st.st_atime;
  }
#endif

  return 0;
}

std::time_t get_creation_time(const std::filesystem::path& p) {
  if(!std::filesystem::exists(p)) {
    return 0;
  }

#ifdef _WIN32
  WIN32_FILE_ATTRIBUTE_DATA fad;
  if(GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fad)) {
    ULARGE_INTEGER ull;
    ull.LowPart = fad.ftCreationTime.dwLowDateTime;
    ull.HighPart = fad.ftCreationTime.dwHighDateTime;
    // Convert 100-nanosecond intervals to seconds and adjust epoch
    // 11644473600 is the number of seconds between 1601 and 1970
    return (std::time_t)(ull.QuadPart / 10000000ULL - 11644473600ULL);
  }

#elif __APPLE__
  struct stat st;
  if(stat(p.c_str(), &st) == 0) {
    return st.st_birthtime; // macOS provides birthtime in the standard stat struct
  }

#else
  // Linux Implementation using statx
  struct statx stx;
  if(syscall(SYS_statx, AT_FDCWD, p.c_str(), AT_STATX_SYNC_AS_STAT, STATX_BTIME, &stx) ==
     0) {
    if(stx.stx_mask & STATX_BTIME) {
      return (std::time_t)stx.stx_btime.tv_sec;
    }
  }
#endif

  return 0; // Failure or not supported by filesystem
}

#ifndef _WIN32
bool on_other_device(char const* path, dev_t root_device) {
  struct stat s{};
  return ::lstat(path, &s) == 0 && s.st_dev != root_device;
}
#endif

} // namespace

void RecordCollector::collect_path_impl(
    PathView path,
    Directory path_id,
    std::span<Path const> excluded_paths,
    detail::Executor& /*executor*/) {
  detail::Exclusions const excluded(excluded_paths);
#ifndef _WIN32
  // Directories on other volumes are neither recorded nor read, so a scan
  // stays on its root's volume.
  struct stat root_stat{};
  bool const have_root_device = ::stat(
                                    std::string(path.string_view()).c_str(),
                                    &root_stat) == 0;
#endif
  auto&& db = target_->target();
  using namespace std::filesystem;
  std::filesystem::path root_path;
  root_path.assign(path.string_view().begin(), path.string_view().end());
  std::vector<Directory> directory_stack;
  directory_stack.push_back(path_id);
  recursive_directory_iterator f(root_path, directory_options::skip_permission_denied);
  for(std::error_code ec_inc; f != recursive_directory_iterator();
      f.increment(ec_inc)) {
    try {
      if(ec_inc) {
        f.pop();
        ec_inc.clear();
        continue;
      }
      std::error_code ec;
      // Symbolic links aren't followed or recorded, as with the other
      // collectors. Following one to a directory would record it without
      // its contents, since the iterator doesn't descend through it.
      auto const stat = f->symlink_status(ec);
      if(ec) {
        continue;
      }

      auto const depth = f.depth();
      directory_stack.resize(depth + 1);
      if(is_directory(stat)) {
        // Only directories with an excluded directory's name need their
        // paths compared, so the name is read from the path in place.
        using NativeView = std::basic_string_view<std::filesystem::path::value_type>;
        bool const excluded_here = excluded.may_exclude(
                                       detail::Exclusions::leaf(
                                           NativeView(f->path().native()))) &&
                                   excluded.contains(f->path().string());
        if(excluded_here
#ifndef _WIN32
           || (have_root_device &&
               on_other_device(f->path().c_str(), root_stat.st_dev))
#endif
        ) {
          f.disable_recursion_pending();
          continue;
        }
        auto const parent = directory_stack.back();
        std::string const dir_name = f->path().filename().string();
        auto dir_properties = RecordProperties(dir_name);

        if(db.directory_columns().has_created()) {
          auto ct = get_creation_time(f->path());
          dir_properties.created(ct);
        }
        if(db.directory_columns().has_modified()) {
          auto const lwt = last_write_time(f->path(), ec);
          if(ec) {
            std::cerr << "Failed to retrieve modified time for " << f->path()
                      << "\n";
          }
          dir_properties.modified(ft_t_to_time_t(lwt));
        }
        if(db.directory_columns().has_accessed()) {
          auto lwt = get_last_access_time(f->path());
          dir_properties.accessed(lwt);
        }

        auto new_idx = target_->add_directory_unordered(parent, dir_properties);
        report_progress();
        directory_stack.push_back(new_idx);
      }
      else if(is_regular_file(stat)) {
        // RecordProperties refers to the name, so it has to outlive it.
        std::string const file_name = f->path().filename().string();
        auto file_properties = RecordProperties(file_name);

        if(db.file_columns().has_created()) {
          auto ct = get_creation_time(f->path());
          file_properties.created(ct);
        }

        if(db.file_columns().has_modified()) {
          auto const lwt = last_write_time(f->path(), ec);
          if(ec) {
            std::cerr << "Failed to retrieve modified time for " << f->path()
                      << "\n";
          }
          file_properties.modified(ft_t_to_time_t(lwt));
        }

        if(db.file_columns().has_accessed()) {
          auto lwt = get_last_access_time(f->path());
          file_properties.accessed(lwt);
        }

        if(db.file_columns().has_size()) {
          auto fs = file_size(f->path(), ec);
          if(ec) {
            std::cerr << "Failed to retrieve file size for " << f->path() << "\n";
          }
          file_properties.size(fs);
        }

        auto new_idx = target_->add_file_unordered(
            directory_stack.back(),
            file_properties);
      }
    }
    // NOLINTNEXTLINE(bugprone-empty-catch): skips files that can't be read
    catch(...) {
    }
  }
}

// The scan classifies entries by symlink_status, so symbolic links are
// neither followed nor recorded.
bool RecordCollector::collects(
    PathView root,
    PathView path,
    std::span<Path const> excluded_paths) {
#ifndef _WIN32
  struct stat root_stat{};
  bool const have_root_device = ::stat(
                                    std::string(root.string_view()).c_str(),
                                    &root_stat) == 0;
  auto const same_device = [&](PathView at) {
    return !have_root_device ||
           !on_other_device(Path(at).c_str(), root_stat.st_dev);
  };
#else
  auto const same_device = [](PathView) { return true; };
#endif
  auto status = [](PathView at) {
    std::error_code ec;
    return std::filesystem::symlink_status(
        std::filesystem::path(at.string_view().begin(), at.string_view().end()),
        ec);
  };
  return detail::collects_below(
      root,
      path,
      detail::Exclusions(excluded_paths),
      [&](PathView dir) {
        return std::filesystem::is_directory(status(dir)) && same_device(dir);
      },
      [&](PathView record) {
        auto const stat = status(record);
        return (std::filesystem::is_directory(stat) && same_device(record)) ||
               std::filesystem::is_regular_file(stat);
      });
}
} // namespace fsdb
