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
#define NOMINMAX            1
#define WIN32_LEAN_AND_MEAN 1

#include "fsdb/RecordCollector.hpp" // IWYU pragma: associated

#include "CollectsPath.hpp"
#include "Time.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"
#include "win32/RecordCollectorMft.hpp"

#include <windows.h>
#include <boost/nowide/convert.hpp>
#include <cstdint>
#include <cwchar>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace fsdb {
namespace {

// Closes a find handle when it goes out of scope.
class FindHandle {
 public:
  explicit FindHandle(HANDLE handle)
      : handle_(handle) {
  }
  ~FindHandle() {
    if(*this) {
      FindClose(handle_);
    }
  }
  FindHandle(FindHandle const&) = delete;
  FindHandle& operator=(FindHandle const&) = delete;

  explicit operator bool() const {
    return handle_ != INVALID_HANDLE_VALUE;
  }

  HANDLE get() const {
    return handle_;
  }

 private:
  HANDLE handle_;
};

HANDLE find_first(std::wstring const& pattern, WIN32_FIND_DATAW& data) {
  return FindFirstFileExW(
      pattern.c_str(),
      FindExInfoBasic,
      &data,
      FindExSearchNameMatch,
      nullptr,
      FIND_FIRST_EX_LARGE_FETCH);
}

// Links, symbolic links and junctions, aren't followed or recorded, as with
// the other collectors. Some junctions in user profiles lead back to their
// parents, so following them wouldn't end. Other reparse points, such as
// cloud file placeholders, are recorded like anything else. Volume mount
// points are name surrogate reparse points too, so a scan stays on its
// root's volume.
bool is_link(WIN32_FIND_DATAW const& data) {
  return (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
         IsReparseTagNameSurrogate(data.dwReserved0);
}

bool is_directory(WIN32_FIND_DATAW const& data) {
  return data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
}

std::wstring widen(PathView path) {
  auto const s = detail::without_trailing_separators(path).string_view();
  return boost::nowide::widen(s.data(), s.size());
}

// What's at path itself, rather than what's in it.
std::optional<WIN32_FIND_DATAW> find_entry(PathView path) {
  WIN32_FIND_DATAW data;
  FindHandle find(find_first(widen(path), data));
  if(!find) {
    return std::nullopt;
  }
  return data;
}

} // namespace

void RecordCollector::collect_path_impl(
    PathView path,
    Directory path_id,
    std::span<Path const> excluded_paths,
    detail::Executor& /*executor*/) {
  if(try_collect_mft(path, path_id, excluded_paths, *target_, [this] {
       report_progress();
     })) {
    return;
  }

  detail::Exclusions const excluded(excluded_paths);
  struct PendingDirectory {
    Directory id;
    // Ends with a separator.
    std::wstring path;
  };
  std::wstring root = widen(path);
  if(root.empty() || (root.back() != L'\\' && root.back() != L'/')) {
    root.push_back(L'\\');
  }
  std::vector<PendingDirectory> pending;
  pending.push_back({path_id, std::move(root)});

  while(!pending.empty()) {
    PendingDirectory dir = std::move(pending.back());
    pending.pop_back();

    WIN32_FIND_DATAW data;
    FindHandle find(find_first(dir.path + L'*', data));
    if(!find) {
      // Directories that can't be read, such as ones access is denied to,
      // are left empty.
      continue;
    }
    do {
      if(wcscmp(data.cFileName, L".") == 0 ||
         wcscmp(data.cFileName, L"..") == 0 || is_link(data)) {
        continue;
      }
      // RecordProperties refers to the name, so it has to outlive it.
      std::string const name = boost::nowide::narrow(data.cFileName);
      auto properties = RecordProperties(name)
                            .created(filetime_to_time_t(data.ftCreationTime))
                            .modified(filetime_to_time_t(data.ftLastWriteTime))
                            .accessed(filetime_to_time_t(data.ftLastAccessTime));
      if(is_directory(data)) {
        // Excluded directories are neither recorded nor read.
        // Only those with an excluded directory's name need their paths
        // compared, which is the only time one is converted.
        if(excluded.may_exclude(std::wstring_view(data.cFileName)) &&
           excluded.contains(boost::nowide::narrow(dir.path + data.cFileName))) {
          continue;
        }
        auto id = target_->add_directory_unordered(dir.id, properties);
        report_progress();
        pending.push_back({id, dir.path + data.cFileName + L'\\'});
      }
      else {
        properties.size(
            (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) |
            data.nFileSizeLow);
        target_->add_file_unordered(dir.id, properties);
      }
    } while(FindNextFileW(find.get(), &data));
  }
}

// The scan records everything but links, and descends into directories.
bool RecordCollector::collects(
    PathView root,
    PathView path,
    std::span<Path const> excluded_paths) {
  return detail::collects_below(
      root,
      path,
      detail::Exclusions(excluded_paths),
      [](PathView dir) {
        auto entry = find_entry(dir);
        return entry && is_directory(*entry) && !is_link(*entry);
      },
      [](PathView record) {
        auto entry = find_entry(record);
        return entry && !is_link(*entry);
      });
}

} // namespace fsdb
