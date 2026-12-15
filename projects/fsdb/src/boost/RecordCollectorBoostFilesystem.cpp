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

#include "CollectsPath.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"

#include <boost/filesystem/directory.hpp>
#include <boost/filesystem/file_status.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/iterator/iterator_facade.hpp>
#include <boost/system/errc.hpp>
#include <boost/type_traits/decay.hpp>
#include <boost/version.hpp>
#include <ctime>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <sys/stat.h>
#endif

namespace fsdb {
namespace {

std::time_t get_last_access_time(const boost::filesystem::path& p) {
  if(!boost::filesystem::exists(p)) {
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
  using namespace boost::filesystem;
  class path root_path{path.string_view().begin(), path.string_view().end()};
  std::vector<Directory> directory_stack;
  directory_stack.push_back(path_id);
  for(recursive_directory_iterator f(
          root_path,
          directory_options::skip_permission_denied |
              directory_options::pop_on_error);
      f != recursive_directory_iterator();
      ++f) {
    try {
      boost::system::error_code ec;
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
        using NativeView = std::basic_string_view<boost::filesystem::path::value_type>;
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
          auto lwt = creation_time(f->path(), ec);
          if(ec) {
            std::cerr << "Failed to retrieve modified time for " << f->path()
                      << "\n";
          }
          dir_properties.created(lwt);
        }
        if(db.directory_columns().has_modified()) {
          auto lwt = last_write_time(f->path(), ec);
          if(ec) {
            std::cerr << "Failed to retrieve modified time for " << f->path()
                      << "\n";
          }
          dir_properties.modified(lwt);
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
          auto lwt = creation_time(f->path(), ec);
          if(ec) {
            std::cerr << "Failed to retrieve modified time for " << f->path()
                      << "\n";
          }
          file_properties.created(lwt);
        }

        if(db.file_columns().has_modified()) {
          auto lwt = last_write_time(f->path(), ec);
          if(ec) {
            std::cerr << "Failed to retrieve modified time for " << f->path()
                      << "\n";
          }
          file_properties.modified(lwt);
        }

        if(db.file_columns().has_created()) {
          auto ct = creation_time(f->path(), ec);
          if(ec) {
            std::cerr << "Failed to retrieve modified time for " << f->path()
                      << "\n";
          }
          file_properties.created(ct);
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
    boost::system::error_code ec;
    return boost::filesystem::symlink_status(
        boost::filesystem::path(at.string_view().begin(), at.string_view().end()),
        ec);
  };
  return detail::collects_below(
      root,
      path,
      detail::Exclusions(excluded_paths),
      [&](PathView dir) {
        return boost::filesystem::is_directory(status(dir)) && same_device(dir);
      },
      [&](PathView record) {
        auto const stat = status(record);
        return (boost::filesystem::is_directory(stat) && same_device(record)) ||
               boost::filesystem::is_regular_file(stat);
      });
}
} // namespace fsdb
