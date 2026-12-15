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

#include "win32/RecordCollectorMft.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <boost/nowide/convert.hpp>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <exception>
#include <functional>
#include <ranges>
#include <span>
#include <string>
#include <vector>

#include "absl/log/log.h"
#include "ntfs/MftParser.hpp"
#include "ntfs/Volume.hpp"

namespace fsdb {

namespace {

// Reserved NTFS metadata record range (0..15), where record 5 is the root
// directory "." and record 11 is "$Extend".
constexpr ntfs::MftRecordId kDefaultNtfsRootRecordId = 5;
constexpr ntfs::MftRecordId kFirstUserMftRecordId = 16;

enum class DirState : std::uint8_t {
  Unvisited = 0,
  Visiting = 1,
  Skipped = 2,
  Added = 3,
};

bool is_ntfs_volume_root(PathView path, std::wstring& out_volume_device) {
  PathView const clean = detail::without_trailing_separators(path);
  if(clean.empty()) {
    return false;
  }

  std::wstring given = boost::nowide::widen(
      clean.string_view().data(),
      clean.string_view().size());
  for(wchar_t& c : given) {
    if(c == L'/') {
      c = L'\\';
    }
  }
  if(given.back() != L'\\') {
    given.push_back(L'\\');
  }

  auto const vol_root = ntfs::volume_root_from_path(clean.string_view());
  if(!vol_root || _wcsicmp(given.c_str(), vol_root->c_str()) != 0) {
    return false;
  }

  std::array<wchar_t, MAX_PATH + 1> fs_name{};
  if(!GetVolumeInformationW(
         vol_root->c_str(),
         nullptr,
         0,
         nullptr,
         nullptr,
         nullptr,
         fs_name.data(),
         static_cast<DWORD>(fs_name.size()))) {
    return false;
  }
  if(std::wstring_view(fs_name.data()) != L"NTFS") {
    return false;
  }

  auto device = ntfs::volume_device_from_path(clean.string_view());
  if(!device) {
    return false;
  }
  out_volume_device = std::move(*device);
  return true;
}

} // namespace

void populate_from_mft_records(
    BulkRecordAdder& adder,
    Directory root_id,
    PathView root_path,
    std::span<ntfs::MftRecord const> records,
    detail::Exclusions const& excluded,
    std::function<void()> const& on_directory_added) {
  if(records.empty()) {
    return;
  }

  ntfs::MftRecordId root_mft_id = kDefaultNtfsRootRecordId;
  ntfs::MftRecordId max_dir_id = kDefaultNtfsRootRecordId;
  for(ntfs::MftRecord const& r : records) {
    if(r.directory) {
      if(r.name == "." && r.id == r.parent) {
        root_mft_id = r.id;
      }
      max_dir_id = std::max(max_dir_id, r.id);
    }
  }

  std::size_t const table_size = static_cast<std::size_t>(max_dir_id) + 1;
  std::vector<ntfs::MftRecord const*> dir_records(table_size, nullptr);
  std::vector<DirState> dir_state(table_size, DirState::Unvisited);
  std::vector<Directory> dir_handles(table_size);

  dir_state[root_mft_id] = DirState::Added;
  dir_handles[root_mft_id] = root_id;

  std::size_t const metadata_limit = std::min<std::size_t>(
      kFirstUserMftRecordId,
      table_size);
  for(std::size_t id = 0; id < metadata_limit; ++id) {
    if(id != root_mft_id) {
      dir_state[id] = DirState::Skipped;
    }
  }

  for(ntfs::MftRecord const& r : records) {
    if(!r.directory || r.id == root_mft_id || r.id < kFirstUserMftRecordId) {
      continue;
    }
    if(r.is_link || r.name.empty()) {
      dir_state[r.id] = DirState::Skipped;
    }
    else {
      dir_records[r.id] = &r;
    }
  }

  std::string root_prefix =
      detail::without_trailing_separators(root_path).generic_string();
  while(!root_prefix.empty() && root_prefix.back() == '/') {
    root_prefix.pop_back();
  }

  std::vector<StringView> path_segments;
  auto build_dir_path = [&](ntfs::MftRecordId id) {
    path_segments.clear();
    ntfs::MftRecordId cur = id;
    while(cur != root_mft_id && cur < table_size && dir_records[cur]) {
      path_segments.push_back(dir_records[cur]->name);
      cur = dir_records[cur]->parent;
    }
    std::string full = root_prefix;
    for(StringView seg : std::views::reverse(path_segments)) {
      full.push_back('/');
      full.append(seg.data(), seg.size());
    }
    return full;
  };

  std::vector<ntfs::MftRecordId> chain;
  for(ntfs::MftRecord const& r : records) {
    if(!r.directory || r.id >= table_size ||
       dir_state[r.id] != DirState::Unvisited) {
      continue;
    }

    ntfs::MftRecordId cur = r.id;
    while(cur < table_size && dir_state[cur] == DirState::Unvisited &&
          dir_records[cur] != nullptr) {
      dir_state[cur] = DirState::Visiting;
      chain.push_back(cur);
      cur = dir_records[cur]->parent;
    }

    if(cur >= table_size || dir_state[cur] != DirState::Added) {
      for(ntfs::MftRecordId id : chain) {
        dir_state[id] = DirState::Skipped;
      }
      chain.clear();
      continue;
    }

    bool skip_descendants = false;
    for(ntfs::MftRecordId id : std::views::reverse(chain)) {
      if(skip_descendants) {
        dir_state[id] = DirState::Skipped;
        continue;
      }
      ntfs::MftRecord const& d = *dir_records[id];
      if(!excluded.empty() && excluded.may_exclude(StringView(d.name)) &&
         excluded.contains(build_dir_path(id))) {
        dir_state[id] = DirState::Skipped;
        skip_descendants = true;
        continue;
      }

      auto properties = RecordProperties(d.name)
                            .created(d.created)
                            .modified(d.modified)
                            .accessed(d.accessed)
                            .size(0);
      dir_handles[id] = adder.add_directory_unordered(
          dir_handles[d.parent],
          properties);
      dir_state[id] = DirState::Added;
      if(on_directory_added) {
        on_directory_added();
      }
    }
    chain.clear();
  }

  for(ntfs::MftRecord const& r : records) {
    if(r.directory || r.is_link || r.name.empty() ||
       (r.id < kFirstUserMftRecordId && r.id != root_mft_id)) {
      continue;
    }
    if(r.parent >= table_size || dir_state[r.parent] != DirState::Added) {
      continue;
    }

    auto properties = RecordProperties(r.name)
                          .created(r.created)
                          .modified(r.modified)
                          .accessed(r.accessed)
                          .size(r.size);
    adder.add_file_unordered(dir_handles[r.parent], properties);
  }
}

bool try_collect_mft(
    PathView path,
    Directory path_id,
    std::span<Path const> excluded_paths,
    BulkRecordAdder& adder,
    std::function<void()> const& on_directory_added) {
  std::wstring volume_device;
  if(!is_ntfs_volume_root(path, volume_device)) {
    return false;
  }

  std::vector<ntfs::MftRecord> records;
  try {
    ntfs::MftParser parser;
    parser.open(std::move(volume_device));
    records = parser.read_all();
  }
  catch(std::exception const& ex) {
    VLOG(1) << "Direct MFT scan unavailable for " << path.string_view() << " ("
            << ex.what() << "); falling back to directory walk.";
    return false;
  }

  LOG(INFO) << "Populating " << path.string_view() << " from " << records.size()
            << " MFT records.";
  populate_from_mft_records(
      adder,
      path_id,
      path,
      records,
      detail::Exclusions(excluded_paths),
      on_directory_added);
  return true;
}

} // namespace fsdb
