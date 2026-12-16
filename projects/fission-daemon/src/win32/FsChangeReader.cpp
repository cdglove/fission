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

#include "fission_daemon/FsChangeReader.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <boost/filesystem/operations.hpp>
#include <boost/nowide/convert.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "EventPage.hpp"
#include "absl/log/log.h"
#include "fsdb/Path.hpp"
#include "fsdb/PathStat.hpp"
#include "fsdb/RecordCollector.hpp"
#include "ntfs/UsnParser.hpp"
#include "ntfs/Volume.hpp"

namespace fission_daemon {

namespace {

// Bit 63 distinguishes synthetic multi-volume checkpoint tokens from single
// NTFS volume USNs (which are non-negative signed 64-bit file offsets).
constexpr std::uint64_t kMultiVolumeTokenBit = 1ULL << 63;
constexpr std::uint64_t kMftIndexMask = 0x0000ffffffffffffULL;
constexpr std::uint64_t kNtfsRootMftId = 5;
constexpr std::uint64_t kNtfsExtendMftId = 11;
constexpr std::uint64_t kFirstUserMftId = 16;

struct OpenedVolume {
  std::wstring device;
  std::string dos_root;
  std::string history_id;
  ntfs::UsnParser parser;
};

std::string format_history_id(std::wstring_view device, std::uint64_t journal_id) {
  std::array<char, 32> hex_buf{};
  std::snprintf(
      hex_buf.data(),
      hex_buf.size(),
      "%016llx",
      static_cast<unsigned long long>(journal_id));
  std::string id = boost::nowide::narrow(device.data(), device.size());
  for(char& c : id) {
    if(c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  id.push_back(':');
  id.append(hex_buf.data());
  return id;
}

std::vector<OpenedVolume> open_volumes_for_paths(std::vector<std::string> const& paths) {
  std::vector<OpenedVolume> opened;
  for(std::string const& path : paths) {
    auto device = ntfs::volume_device_from_path(path);
    auto root = ntfs::volume_root_from_path(path);
    if(!device || !root) {
      continue;
    }
    bool const already_open = std::ranges::any_of(opened, [&](OpenedVolume const& v) {
      return _wcsicmp(v.device.c_str(), device->c_str()) == 0;
    });
    if(already_open) {
      continue;
    }

    OpenedVolume vol;
    vol.device = std::move(*device);
    vol.dos_root = boost::nowide::narrow(*root);
    try {
      vol.parser.open(vol.device);
      vol.history_id = format_history_id(vol.device, vol.parser.journal_id());
      opened.push_back(std::move(vol));
    }
    catch(std::exception const& ex) {
      VLOG(1) << "USN change journal unavailable for " << path << " ("
              << ex.what() << ")";
    }
  }

  std::ranges::sort(opened, {}, &OpenedVolume::history_id);
  return opened;
}

std::string normalise_win_path(std::string_view p) {
  std::string out(p);
  for(char& c : out) {
    if(c == '/') {
      c = '\\';
    }
    else if(c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  while(out.size() > 3 && out.back() == '\\') {
    out.pop_back();
  }
  if(out.size() == 2 && out[1] == ':') {
    out.push_back('\\');
  }
  return out;
}

bool win_path_contains(std::string_view root_norm, std::string_view path_norm) {
  if(!path_norm.starts_with(root_norm)) {
    return false;
  }
  return path_norm.size() == root_norm.size() || root_norm.back() == '\\' ||
         path_norm[root_norm.size()] == '\\';
}

struct WatchedRoots {
  struct RootEntry {
    std::string original;
    std::string normalised;
  };
  std::vector<RootEntry> roots;
  std::vector<std::string> excluded_norm;
  std::vector<fsdb::Path> excluded_fsdb;

  WatchedRoots(
      std::vector<std::string> const& mount_points,
      std::vector<std::string> const& excluded_paths)
      : excluded_fsdb(excluded_paths.begin(), excluded_paths.end()) {
    roots.reserve(mount_points.size());
    for(std::string const& mp : mount_points) {
      if(!mp.empty()) {
        roots.push_back({mp, normalise_win_path(mp)});
      }
    }
    excluded_norm.reserve(excluded_paths.size());
    for(std::string const& ex : excluded_paths) {
      if(!ex.empty()) {
        excluded_norm.push_back(normalise_win_path(ex));
      }
    }
  }

  RootEntry const* best_root_for(std::string_view path_norm) const {
    RootEntry const* best = nullptr;
    for(RootEntry const& r : roots) {
      if(win_path_contains(r.normalised, path_norm) &&
         (!best || r.normalised.size() > best->normalised.size())) {
        best = &r;
      }
    }
    return best;
  }

  bool is_excluded(RootEntry const& root, std::string_view path_norm) const {
    for(std::string const& ex : excluded_norm) {
      // A scan's own root is never excluded.
      if(ex == root.normalised) {
        continue;
      }
      if(win_path_contains(ex, path_norm)) {
        return true;
      }
    }
    return false;
  }

  // Checks path containment and exclusions without touching the filesystem.
  bool contains_without_stat(std::string_view path) const {
    std::string const path_norm = normalise_win_path(path);
    RootEntry const* root = best_root_for(path_norm);
    return root != nullptr && !is_excluded(*root, path_norm);
  }

  // Checks that a scan of the containing mount point would collect path.
  bool collects_on_disk(std::string_view path) const {
    std::string const path_norm = normalise_win_path(path);
    RootEntry const* root = best_root_for(path_norm);
    if(!root || is_excluded(*root, path_norm)) {
      return false;
    }
    // Preserve the exact root prefix spelling passed by the caller so
    // PathView element comparison in RecordCollector::collects matches even if
    // the caller used lowercase drive letters.
    std::string root_clean = root->original;
    while(root_clean.size() > 3 &&
          (root_clean.back() == '\\' || root_clean.back() == '/')) {
      root_clean.pop_back();
    }
    std::string adjusted = root_clean;
    std::string_view suffix = path.substr(root->normalised.size());
    if(!suffix.empty()) {
      if(!adjusted.empty() && adjusted.back() != '\\' && adjusted.back() != '/' &&
         suffix.front() != '\\' && suffix.front() != '/') {
        adjusted.push_back('\\');
      }
      adjusted.append(suffix.data(), suffix.size());
    }
    return fsdb::RecordCollector::collects(root->original, adjusted, excluded_fsdb);
  }
};

std::string join_win_path(std::string_view dir, std::string_view leaf) {
  std::string out(dir);
  if(!out.empty() && out.back() != '\\' && out.back() != '/') {
    out.push_back('\\');
  }
  out.append(leaf.data(), leaf.size());
  return out;
}

std::optional<std::string> open_dir_path_by_id(
    HANDLE volume_handle,
    std::uint64_t dir_file_id) {
  FILE_ID_DESCRIPTOR desc{};
  desc.dwSize = sizeof(desc);
  desc.Type = FileIdType;
  desc.FileId.QuadPart = static_cast<LONGLONG>(dir_file_id);

  HANDLE dir_handle = OpenFileById(
      volume_handle,
      &desc,
      0,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
      nullptr,
      FILE_FLAG_BACKUP_SEMANTICS);
  if(dir_handle == INVALID_HANDLE_VALUE) {
    return std::nullopt;
  }

  struct HandleCloser {
    HANDLE h;
    ~HandleCloser() {
      CloseHandle(h);
    }
  } const closer{dir_handle};

  std::array<wchar_t, 1024> stack_buf{};
  DWORD len = GetFinalPathNameByHandleW(
      dir_handle,
      stack_buf.data(),
      static_cast<DWORD>(stack_buf.size()),
      VOLUME_NAME_DOS);
  std::wstring wide_path;
  if(len > 0 && len < stack_buf.size()) {
    wide_path.assign(stack_buf.data(), len);
  }
  else if(len >= stack_buf.size()) {
    wide_path.resize(len + 1, L'\0');
    DWORD const len2 = GetFinalPathNameByHandleW(
        dir_handle,
        wide_path.data(),
        static_cast<DWORD>(wide_path.size()),
        VOLUME_NAME_DOS);
    if(len2 == 0 || len2 >= wide_path.size()) {
      return std::nullopt;
    }
    wide_path.resize(len2);
  }
  else {
    return std::nullopt;
  }

  std::wstring_view view(wide_path);
  if(view.starts_with(L"\\\\?\\UNC\\")) {
    std::wstring unc = L"\\\\";
    unc.append(view.substr(8));
    return boost::nowide::narrow(unc);
  }
  if(view.starts_with(L"\\\\?\\")) {
    view.remove_prefix(4);
  }
  return boost::nowide::narrow(view.data(), view.size());
}

bool win_path_exists(std::string const& path) {
  std::wstring const w = boost::nowide::widen(path);
  return GetFileAttributesW(w.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::size_t path_depth(std::string_view path) {
  std::size_t depth = 0;
  for(char c : path) {
    if(c == '\\' || c == '/') {
      ++depth;
    }
  }
  return depth;
}

void populate_stats(
    ChangeRecord& rec,
    RequestChangesSince const& request,
    fsdb::PathStat const& stat_tool) {
  if(rec.change_type == ChangeRecord::RecordChangeType::Delete) {
    return;
  }

  bool const want_size = rec.is_directory ? request.include_directory_size
                                          : request.include_file_size;
  bool const want_created = rec.is_directory
                                ? request.include_directory_created_date
                                : request.include_file_created_date;
  bool const want_modified = rec.is_directory
                                 ? request.include_directory_modified_date
                                 : request.include_file_modified_date;
  bool const want_accessed = rec.is_directory
                                 ? request.include_directory_accessed_date
                                 : request.include_file_accessed_date;
  if(!want_size && !want_created && !want_modified && !want_accessed) {
    return;
  }

  try {
    fsdb::RecordProperties const props = stat_tool.stat(rec.path);
    if(want_size) {
      rec.size = props.size();
    }
    if(want_created) {
      rec.created_date = props.created();
    }
    if(want_modified) {
      rec.modified_date = props.modified();
    }
    if(want_accessed) {
      rec.accessed_date = props.accessed();
    }
  }
  // NOLINTNEXTLINE(bugprone-empty-catch): non-fatal if stat fails
  catch(...) {
  }
}

std::string lower_win_name(std::string_view name) {
  if(name.empty()) {
    return {};
  }
  bool all_ascii = true;
  for(char const c : name) {
    if((static_cast<unsigned char>(c) & 0x80u) != 0) {
      all_ascii = false;
      break;
    }
  }
  if(all_ascii) {
    std::string out(name);
    for(char& c : out) {
      if(c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
    }
    return out;
  }

  std::wstring const wide = boost::nowide::widen(name.data(), name.size());
  if(wide.empty()) {
    return std::string(name);
  }
  int const mapped_len = LCMapStringEx(
      LOCALE_NAME_INVARIANT,
      LCMAP_LOWERCASE,
      wide.data(),
      static_cast<int>(wide.size()),
      nullptr,
      0,
      nullptr,
      nullptr,
      0);
  if(mapped_len <= 0) {
    return std::string(name);
  }
  std::wstring lowered(static_cast<std::size_t>(mapped_len), L'\0');
  LCMapStringEx(
      LOCALE_NAME_INVARIANT,
      LCMAP_LOWERCASE,
      wide.data(),
      static_cast<int>(wide.size()),
      lowered.data(),
      mapped_len,
      nullptr,
      nullptr,
      0);
  return boost::nowide::narrow(lowered);
}

class SimpleDirResolver {
 public:
  SimpleDirResolver(HANDLE volume_handle, std::string dos_root)
      : volume_handle_(volume_handle)
      , dos_root_(std::move(dos_root)) {
  }

  std::optional<std::string> resolve(std::uint64_t dir_file_id) {
    std::uint64_t const mft_id = dir_file_id & kMftIndexMask;
    if(mft_id == kNtfsRootMftId) {
      return dos_root_;
    }
    if(mft_id < kFirstUserMftId) {
      return std::nullopt;
    }
    auto const cached = cache_.find(dir_file_id);
    if(cached != cache_.end()) {
      return cached->second;
    }
    auto resolved = open_dir_path_by_id(volume_handle_, dir_file_id);
    cache_.emplace(dir_file_id, resolved);
    return resolved;
  }

  std::unordered_map<std::uint64_t, std::optional<std::string>> const& cache()
      const {
    return cache_;
  }

 private:
  HANDLE volume_handle_;
  std::string dos_root_;
  std::unordered_map<std::uint64_t, std::optional<std::string>> cache_;
};

struct DirLoc {
  std::uint64_t parent_id = 0;
  std::string name;
};

struct ItemSummary {
  std::uint64_t file_id = 0;
  bool is_directory = false;
  bool existed_at_start = false;
  bool deleted = false;
  bool modified = false;
  bool saw_rename = false;
  std::int64_t last_rename_usn = -1;
  std::uint64_t start_parent_id = 0;
  std::string start_name;
  std::uint64_t end_parent_id = 0;
  std::string end_name;
};

// Tracks directory paths as they evolve step-by-step across a USN batch so
// deletes and renames resolve against the exact directory paths that existed
// at that point in the journal.
class HistoricalDirTracker {
 public:
  HistoricalDirTracker(
      HANDLE volume_handle,
      std::string dos_root,
      std::unordered_map<std::uint64_t, ItemSummary> const& summaries,
      std::unordered_map<std::uint64_t, std::optional<std::string>> const&
          pre_resolved)
      : volume_handle_(volume_handle)
      , dos_root_(std::move(dos_root))
      , pre_resolved_(pre_resolved) {
    for(auto const& [id, s] : summaries) {
      if(!s.is_directory) {
        continue;
      }
      active_dirs_.insert(id);
      if(s.existed_at_start) {
        live_dirs_[id] = {s.start_parent_id, s.start_name};
      }
      // An untouched subdirectory can only change path during the batch if one
      // of its pre-existing, surviving ancestors was renamed in the batch.
      if(s.existed_at_start && !s.deleted && s.saw_rename) {
        if(auto disk_path = resolve_disk_path(id)) {
          std::string norm = normalise_win_path(*disk_path);
          renamed_anchors_.push_back({id, std::move(*disk_path), std::move(norm)});
        }
      }
    }
    std::ranges::sort(renamed_anchors_, [](Anchor const& a, Anchor const& b) {
      return a.norm_path.size() > b.norm_path.size();
    });
  }

  std::optional<std::string> resolve(std::uint64_t dir_file_id, int depth = 0) {
    if(depth > 64) {
      return std::nullopt;
    }
    std::uint64_t const mft_id = dir_file_id & kMftIndexMask;
    if(mft_id == kNtfsRootMftId) {
      return dos_root_;
    }
    if(mft_id < kFirstUserMftId) {
      return std::nullopt;
    }

    if(active_dirs_.contains(dir_file_id)) {
      auto const it = live_dirs_.find(dir_file_id);
      if(it == live_dirs_.end() || it->second.parent_id == dir_file_id ||
         it->second.name.empty()) {
        return std::nullopt;
      }
      auto const parent = resolve(it->second.parent_id, depth + 1);
      if(!parent) {
        return std::nullopt;
      }
      return join_win_path(*parent, it->second.name);
    }

    StaticEntry const& entry = lookup_static(dir_file_id);
    if(!entry.valid) {
      return std::nullopt;
    }
    if(entry.anchor_id == 0) {
      return entry.rel_or_full_path;
    }
    auto const anchor_path = resolve(entry.anchor_id, depth + 1);
    if(!anchor_path) {
      return std::nullopt;
    }
    return entry.rel_or_full_path.empty()
               ? *anchor_path
               : join_win_path(*anchor_path, entry.rel_or_full_path);
  }

  void on_dir_create(std::uint64_t dir_id, std::uint64_t parent_id, std::string const& name) {
    live_dirs_[dir_id] = {parent_id, name};
  }

  void on_dir_rename(std::uint64_t dir_id, std::uint64_t parent_id, std::string const& name) {
    live_dirs_[dir_id] = {parent_id, name};
  }

  void on_dir_delete(std::uint64_t dir_id) {
    live_dirs_.erase(dir_id);
  }

  DirLoc const* live_loc(std::uint64_t dir_id) const {
    auto const it = live_dirs_.find(dir_id);
    return it != live_dirs_.end() ? &it->second : nullptr;
  }

  std::uint64_t parent_or_anchor(std::uint64_t dir_id) {
    std::uint64_t const mft_id = dir_id & kMftIndexMask;
    if(mft_id < kFirstUserMftId) {
      return 0;
    }
    if(active_dirs_.contains(dir_id)) {
      auto const* loc = live_loc(dir_id);
      return loc ? loc->parent_id : 0;
    }
    StaticEntry const& entry = lookup_static(dir_id);
    return entry.valid ? entry.anchor_id : 0;
  }

 private:
  struct Anchor {
    std::uint64_t file_id = 0;
    std::string disk_path;
    std::string norm_path;
  };

  struct StaticEntry {
    bool valid = false;
    std::uint64_t anchor_id = 0;
    std::string rel_or_full_path;
  };

  std::optional<std::string> resolve_disk_path(std::uint64_t dir_file_id) const {
    if(auto const it = pre_resolved_.find(dir_file_id);
       it != pre_resolved_.end()) {
      return it->second;
    }
    return open_dir_path_by_id(volume_handle_, dir_file_id);
  }

  StaticEntry const& lookup_static(std::uint64_t dir_file_id) {
    auto const cached = static_cache_.find(dir_file_id);
    if(cached != static_cache_.end()) {
      return cached->second;
    }

    StaticEntry entry;
    if(auto disk_path = resolve_disk_path(dir_file_id)) {
      std::string const norm = normalise_win_path(*disk_path);
      bool matched = false;
      for(Anchor const& anchor : renamed_anchors_) {
        if(anchor.file_id != dir_file_id &&
           anchor.disk_path.size() <= disk_path->size() &&
           win_path_contains(anchor.norm_path, norm)) {
          entry.valid = true;
          entry.anchor_id = anchor.file_id;
          std::string_view suffix(*disk_path);
          suffix.remove_prefix(anchor.disk_path.size());
          while(!suffix.empty() &&
                (suffix.front() == '\\' || suffix.front() == '/')) {
            suffix.remove_prefix(1);
          }
          entry.rel_or_full_path.assign(suffix.data(), suffix.size());
          matched = true;
          break;
        }
      }
      if(!matched) {
        entry.valid = true;
        entry.anchor_id = 0;
        entry.rel_or_full_path = std::move(*disk_path);
      }
    }

    return static_cache_.emplace(dir_file_id, std::move(entry)).first->second;
  }

  HANDLE volume_handle_;
  std::string dos_root_;
  std::unordered_map<std::uint64_t, std::optional<std::string>> const&
      pre_resolved_;
  std::unordered_set<std::uint64_t> active_dirs_;
  std::unordered_map<std::uint64_t, DirLoc> live_dirs_;
  std::vector<Anchor> renamed_anchors_;
  std::unordered_map<std::uint64_t, StaticEntry> static_cache_;
};

struct SlotKey {
  std::uint64_t parent_id = 0;
  std::string lower_name;
  bool operator==(SlotKey const&) const = default;
};

struct SlotKeyHash {
  std::size_t operator()(SlotKey const& k) const noexcept {
    std::size_t const h1 = std::hash<std::uint64_t>{}(k.parent_id);
    std::size_t const h2 = std::hash<std::string>{}(k.lower_name);
    return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
  }
};

struct LiveSlot {
  SlotKey key;
  std::string exact_name;
};

void append_volume_changes(
    HANDLE volume_handle,
    std::string const& dos_root,
    std::vector<ntfs::UsnRecord> const& raw_records,
    std::unordered_map<std::uint64_t, std::optional<std::string>> const&
        pre_resolved,
    WatchedRoots const& watched,
    RequestChangesSince const& request,
    fsdb::PathStat const& stat_tool,
    std::vector<ChangeRecord>& out_changes) {
  using ntfs::UsnAttribute;
  using ntfs::UsnReason;

  std::unordered_map<std::uint64_t, ItemSummary> summaries;
  std::vector<std::uint64_t> summary_order;
  summaries.reserve(raw_records.size());
  summary_order.reserve(raw_records.size());

  for(ntfs::UsnRecord const& r : raw_records) {
    auto [it, inserted] = summaries.try_emplace(r.file_id);
    ItemSummary& s = it->second;
    if(inserted) {
      summary_order.push_back(r.file_id);
      s.file_id = r.file_id;
      s.existed_at_start = daily::empty(r.reason & UsnReason::FileCreate);
      s.start_parent_id = r.parent_file_id;
      s.start_name = r.name;
      s.end_parent_id = r.parent_file_id;
      s.end_name = r.name;
    }
    s.is_directory = daily::any(r.attributes & UsnAttribute::Directory);
    if(daily::empty(r.reason & UsnReason::RenameOldName) ||
       daily::any(r.reason & UsnReason::RenameNewName)) {
      s.end_parent_id = r.parent_file_id;
      s.end_name = r.name;
    }
    if(daily::any(r.reason & UsnReason::RenameNewName)) {
      s.saw_rename = true;
      s.last_rename_usn = r.usn;
    }
    if(daily::any(r.reason & UsnReason::FileDelete)) {
      s.deleted = true;
    }
    if(daily::any(
           r.reason & (UsnReason::DataOverwrite | UsnReason::DataExtend |
                       UsnReason::DataTruncation | UsnReason::BasicInfoChange))) {
      s.modified = true;
    }
  }

  HistoricalDirTracker tracker(
      volume_handle,
      dos_root,
      summaries,
      pre_resolved);

  // Shadow set of file_ids currently present in fsdb as Phase 1 replays
  // deletes and renames of pre-existing records in chronological USN order.
  std::unordered_set<std::uint64_t> db_known;
  std::unordered_set<std::uint64_t> early_materialized_dirs;
  std::unordered_map<std::uint64_t, LiveSlot> current_slot;
  std::unordered_map<SlotKey, std::uint64_t, SlotKeyHash> occupant_map;

  auto set_live_slot =
      [&](std::uint64_t id, std::uint64_t parent_id, std::string const& name) {
        if(auto old_it = current_slot.find(id); old_it != current_slot.end()) {
          auto occ_it = occupant_map.find(old_it->second.key);
          if(occ_it != occupant_map.end() && occ_it->second == id) {
            occupant_map.erase(occ_it);
          }
        }
        SlotKey key{parent_id, lower_win_name(name)};
        occupant_map[key] = id;
        current_slot[id] = LiveSlot{std::move(key), name};
      };

  auto erase_live_slot = [&](std::uint64_t id) {
    auto it = current_slot.find(id);
    if(it != current_slot.end()) {
      auto occ_it = occupant_map.find(it->second.key);
      if(occ_it != occupant_map.end() && occ_it->second == id) {
        occupant_map.erase(occ_it);
      }
      current_slot.erase(it);
    }
  };

  for(std::uint64_t const id : summary_order) {
    ItemSummary const& s = summaries.at(id);
    if(!s.existed_at_start || s.start_name.empty()) {
      continue;
    }
    auto const pdir = tracker.resolve(s.start_parent_id);
    if(!pdir) {
      continue;
    }
    std::string const path_t0 = join_win_path(*pdir, s.start_name);
    if(watched.contains_without_stat(path_t0)) {
      db_known.insert(id);
      set_live_slot(id, s.start_parent_id, s.start_name);
    }
  }

  auto is_descendant_of = [&](std::uint64_t id, std::uint64_t ancestor_dir_id) {
    auto const sit = current_slot.find(id);
    if(sit == current_slot.end()) {
      return false;
    }
    std::uint64_t cur = sit->second.key.parent_id;
    for(int depth = 0; depth < 64 && cur != 0; ++depth) {
      if(cur == ancestor_dir_id) {
        return true;
      }
      auto const next_it = current_slot.find(cur);
      cur = (next_it != current_slot.end()) ? next_it->second.key.parent_id
                                            : tracker.parent_or_anchor(cur);
    }
    return false;
  };

  auto evict_from_db = [&](std::uint64_t id, std::string_view del_path) {
    ItemSummary const& s = summaries.at(id);
    if(s.is_directory) {
      // Removing a directory in DatabaseUpdater removes its entire subtree, so
      // drop any tracked descendants from db_known as well.
      std::vector<std::uint64_t> descendants;
      for(std::uint64_t const candidate : db_known) {
        if(candidate != id && is_descendant_of(candidate, id)) {
          descendants.push_back(candidate);
        }
      }
      for(std::uint64_t const desc_id : descendants) {
        db_known.erase(desc_id);
        early_materialized_dirs.erase(desc_id);
        erase_live_slot(desc_id);
      }
    }
    db_known.erase(id);
    early_materialized_dirs.erase(id);
    erase_live_slot(id);

    if(!del_path.empty() && watched.contains_without_stat(del_path)) {
      ChangeRecord rec;
      rec.change_type = ChangeRecord::RecordChangeType::Delete;
      rec.is_directory = s.is_directory;
      rec.path = std::string(del_path);
      out_changes.push_back(std::move(rec));
    }
  };

  // Under Win10+ POSIX unlink semantics, a deleted file whose handle is still
  // held open by another process emits FileDelete only when that handle closes,
  // which can lag behind a replacement Rename onto the same path. Evict such a
  // doomed occupant immediately before the replacement takes its slot.
  auto evict_doomed_occupant = [&](SlotKey const& slot, std::uint64_t incoming_id) {
    auto const occ_it = occupant_map.find(slot);
    if(occ_it == occupant_map.end() || occ_it->second == incoming_id) {
      return;
    }
    std::uint64_t const occ_id = occ_it->second;
    if(!db_known.contains(occ_id) || !summaries.at(occ_id).deleted) {
      return;
    }
    auto const pdir = tracker.resolve(slot.parent_id);
    std::string const occ_path = pdir ? join_win_path(
                                            *pdir,
                                            current_slot.at(occ_id).exact_name)
                                      : std::string();
    evict_from_db(occ_id, occ_path);
  };

  // True if dir_id sits inside a pre-existing directory that moved into
  // watched roots from outside; DatabaseUpdater must scan that directory from
  // disk in Phase 2 to pick up its pre-existing contents.
  auto has_imported_unknown_ancestor = [&](std::uint64_t dir_id) {
    std::uint64_t cur = dir_id;
    for(int depth = 0; depth < 64 && cur != 0; ++depth) {
      if((cur & kMftIndexMask) < kFirstUserMftId) {
        break;
      }
      auto const sum_it = summaries.find(cur);
      if(sum_it != summaries.end() && sum_it->second.existed_at_start &&
         !db_known.contains(cur)) {
        return true;
      }
      cur = tracker.parent_or_anchor(cur);
    }
    return false;
  };

  // DatabaseUpdater::ensure_directory creates missing parent directories when
  // applying a Rename; track those newly created directories in db_known so
  // subsequent renames or deletes of them in the same batch stay in sync.
  auto materialize_fresh_ancestors = [&](std::uint64_t dir_id) {
    std::vector<std::uint64_t> chain;
    std::uint64_t cur = dir_id;
    for(int depth = 0; depth < 64 && cur != 0; ++depth) {
      if((cur & kMftIndexMask) < kFirstUserMftId) {
        break;
      }
      auto const sum_it = summaries.find(cur);
      if(sum_it != summaries.end() && !sum_it->second.existed_at_start &&
         !db_known.contains(cur)) {
        chain.push_back(cur);
      }
      cur = tracker.parent_or_anchor(cur);
    }
    for(std::uint64_t const anc_id : std::views::reverse(chain)) {
      DirLoc const* loc = tracker.live_loc(anc_id);
      auto const anc_path = tracker.resolve(anc_id);
      if(!loc || !anc_path || !watched.contains_without_stat(*anc_path)) {
        continue;
      }
      SlotKey const slot{loc->parent_id, lower_win_name(loc->name)};
      evict_doomed_occupant(slot, anc_id);
      db_known.insert(anc_id);
      early_materialized_dirs.insert(anc_id);
      set_live_slot(anc_id, loc->parent_id, loc->name);
    }
  };

  // Phase 1: Replay structural operations (Delete and Rename) on records
  // currently in fsdb in chronological USN order, evolving directory paths
  // alongside them. Transient items (created and deleted in the same batch)
  // and brand-new items are deferred so noisy intermediate steps disappear.
  std::unordered_map<std::uint64_t, DirLoc> pending_old;
  for(ntfs::UsnRecord const& r : raw_records) {
    ItemSummary const& sum = summaries.at(r.file_id);

    if(sum.is_directory && daily::any(r.reason & UsnReason::FileCreate)) {
      tracker.on_dir_create(r.file_id, r.parent_file_id, r.name);
    }

    if(daily::any(r.reason & UsnReason::RenameOldName) &&
       daily::empty(r.reason & UsnReason::RenameNewName)) {
      pending_old[r.file_id] = {r.parent_file_id, r.name};
    }

    if(daily::any(r.reason & UsnReason::RenameNewName)) {
      std::string old_path;
      if(auto const pit = pending_old.find(r.file_id); pit != pending_old.end()) {
        if(!pit->second.name.empty()) {
          if(auto const old_pdir = tracker.resolve(pit->second.parent_id)) {
            old_path = join_win_path(*old_pdir, pit->second.name);
          }
        }
        pending_old.erase(pit);
      }

      if(sum.is_directory) {
        tracker.on_dir_rename(r.file_id, r.parent_file_id, r.name);
      }

      std::string new_path;
      if(!r.name.empty()) {
        if(auto const new_pdir = tracker.resolve(r.parent_file_id)) {
          new_path = join_win_path(*new_pdir, r.name);
        }
      }

      if(db_known.contains(r.file_id)) {
        bool dest_kept = !new_path.empty() &&
                         watched.contains_without_stat(new_path) &&
                         !has_imported_unknown_ancestor(r.parent_file_id);
        if(dest_kept && !sum.deleted && r.usn == sum.last_rename_usn &&
           win_path_exists(new_path) && !watched.collects_on_disk(new_path)) {
          dest_kept = false;
        }

        if(!dest_kept) {
          evict_from_db(r.file_id, old_path);
        }
        else {
          SlotKey const target_slot{r.parent_file_id, lower_win_name(r.name)};
          evict_doomed_occupant(target_slot, r.file_id);
          materialize_fresh_ancestors(r.parent_file_id);
          set_live_slot(r.file_id, r.parent_file_id, r.name);

          if(!old_path.empty() && old_path != new_path) {
            ChangeRecord rec;
            rec.change_type = ChangeRecord::RecordChangeType::Rename;
            rec.is_directory = sum.is_directory;
            rec.old_path = std::move(old_path);
            rec.path = new_path;
            if(!sum.deleted && r.usn == sum.last_rename_usn) {
              populate_stats(rec, request, stat_tool);
            }
            out_changes.push_back(std::move(rec));
          }
        }
      }
    }

    if(daily::any(r.reason & UsnReason::FileDelete)) {
      pending_old.erase(r.file_id);
      std::string del_path;
      if(!r.name.empty()) {
        if(auto const pdir = tracker.resolve(r.parent_file_id)) {
          del_path = join_win_path(*pdir, r.name);
        }
      }
      if(db_known.contains(r.file_id)) {
        evict_from_db(r.file_id, del_path);
      }
      if(sum.is_directory) {
        tracker.on_dir_delete(r.file_id);
      }
    }
  }

  // Phase 2: All pre-existing records have now been deleted or moved to their
  // final locations. Emit Creates (directories outermost-first, then files)
  // for surviving new/imported items, followed by coalesced Modifies.
  std::vector<ChangeRecord> created_dirs;
  std::vector<ChangeRecord> created_files;
  std::vector<ChangeRecord> modifies;

  bool const want_dir_dates = request.include_directory_created_date ||
                              request.include_directory_modified_date ||
                              request.include_directory_accessed_date;

  for(std::uint64_t const id : summary_order) {
    ItemSummary const& sum = summaries.at(id);
    if(sum.deleted || sum.end_name.empty()) {
      continue;
    }
    auto const pdir = tracker.resolve(sum.end_parent_id);
    if(!pdir) {
      continue;
    }
    std::string full_path = join_win_path(*pdir, sum.end_name);
    bool const exists = win_path_exists(full_path);
    bool const is_collected = exists ? watched.collects_on_disk(full_path)
                                     : watched.contains_without_stat(full_path);

    if(!db_known.contains(id)) {
      if(!is_collected) {
        continue;
      }
      ChangeRecord rec;
      rec.change_type = ChangeRecord::RecordChangeType::Create;
      rec.is_directory = sum.is_directory;
      rec.path = std::move(full_path);
      populate_stats(rec, request, stat_tool);
      if(sum.is_directory) {
        created_dirs.push_back(std::move(rec));
      }
      else {
        created_files.push_back(std::move(rec));
      }
      continue;
    }

    if(!is_collected) {
      evict_from_db(id, full_path);
      continue;
    }

    if(early_materialized_dirs.contains(id)) {
      ChangeRecord create_rec;
      create_rec.change_type = ChangeRecord::RecordChangeType::Create;
      create_rec.is_directory = true;
      create_rec.path = full_path;
      populate_stats(create_rec, request, stat_tool);
      created_dirs.push_back(std::move(create_rec));

      if(want_dir_dates && exists) {
        ChangeRecord mod_rec;
        mod_rec.change_type = ChangeRecord::RecordChangeType::Modify;
        mod_rec.is_directory = true;
        mod_rec.path = std::move(full_path);
        populate_stats(mod_rec, request, stat_tool);
        modifies.push_back(std::move(mod_rec));
      }
      continue;
    }

    if(sum.modified && exists) {
      ChangeRecord mod_rec;
      mod_rec.change_type = ChangeRecord::RecordChangeType::Modify;
      mod_rec.is_directory = sum.is_directory;
      mod_rec.path = std::move(full_path);
      populate_stats(mod_rec, request, stat_tool);
      modifies.push_back(std::move(mod_rec));
    }
  }

  std::ranges::stable_sort(created_dirs, {}, [](ChangeRecord const& r) {
    return path_depth(r.path);
  });

  out_changes.reserve(
      out_changes.size() + created_dirs.size() + created_files.size() +
      modifies.size());
  auto append_all = [&](std::vector<ChangeRecord>& src) {
    out_changes.insert(
        out_changes.end(),
        std::make_move_iterator(src.begin()),
        std::make_move_iterator(src.end()));
  };
  append_all(created_dirs);
  append_all(created_files);
  append_all(modifies);
}

} // namespace

class FsChangeReader::Impl {
 public:
  explicit Impl(std::size_t page_bytes)
      : page_bytes_(page_bytes) {
  }
  ~Impl() = default;

  std::uint64_t get_current_change_id(std::vector<std::string> const& paths) const {
    auto volumes = open_volumes_for_paths(paths);
    if(volumes.empty()) {
      return 0;
    }
    return make_checkpoint(volumes);
  }

  std::vector<std::string> history_ids(std::vector<std::string> const& paths) const {
    auto const volumes = open_volumes_for_paths(paths);
    std::vector<std::string> ids;
    ids.reserve(volumes.size());
    for(auto const& v : volumes) {
      ids.push_back(v.history_id);
    }
    ids.erase(std::ranges::unique(ids).begin(), ids.end());
    return ids;
  }

  Status get_changes_since(
      RequestChangesSince const& request,
      ChangesSinceResponse& response) {
    auto const start = std::chrono::steady_clock::now();
    response.header.error_code = ChangesSinceHeader::ErrorCode::Ok;
    response.header.server_first_change_id = 0;
    response.changes.clear();
    response.footer = ChangesSinceFooter();

    if(request.mount_points.empty()) {
      return {StatusCode::InvalidArgument, "mount_points cannot be empty"};
    }

    auto volumes = open_volumes_for_paths(request.mount_points);
    response.footer.history_ids.reserve(volumes.size());
    for(auto const& v : volumes) {
      response.footer.history_ids.push_back(v.history_id);
    }
    response.footer.history_ids.erase(
        std::ranges::unique(response.footer.history_ids).begin(),
        response.footer.history_ids.end());

    if(volumes.empty()) {
      response.footer.last_change_id = 0;
      return Status::ok_status();
    }

    if(request.since != 0 && !request.history_ids.empty()) {
      for(auto const& id : response.footer.history_ids) {
        if(std::ranges::find(request.history_ids, id) == request.history_ids.end()) {
          LOG(WARNING) << "Change history " << id << " is new since change "
                       << request.since;
          response.header.error_code = ChangesSinceHeader::ErrorCode::SinceTooOld;
          response.footer.last_change_id = make_checkpoint(volumes);
          return Status::ok_status();
        }
      }
    }

    if(request.since == 0) {
      response.footer.last_change_id = make_checkpoint(volumes);
      return Status::ok_status();
    }

    std::vector<std::int64_t> start_usns(volumes.size(), 0);
    if(!resolve_start_usns(request.since, volumes, start_usns)) {
      response.header.error_code = ChangesSinceHeader::ErrorCode::SinceTooOld;
      response.footer.last_change_id = make_checkpoint(volumes);
      return Status::ok_status();
    }

    for(std::size_t i = 0; i < volumes.size(); ++i) {
      if(start_usns[i] < volumes[i].parser.begin_id() ||
         start_usns[i] > volumes[i].parser.end_id()) {
        response.header.error_code = ChangesSinceHeader::ErrorCode::SinceTooOld;
        response.header.server_first_change_id = static_cast<std::uint64_t>(
            volumes[i].parser.begin_id());
        response.footer.last_change_id = make_checkpoint(volumes);
        return Status::ok_status();
      }
    }

    WatchedRoots const watched(request.mount_points, request.excluded_paths);
    fsdb::PathStat const stat_tool(
        fsdb::PathStatOptions()
            .size(request.include_file_size || request.include_directory_size)
            .created_date(
                request.include_file_created_date ||
                request.include_directory_created_date)
            .modified_date(
                request.include_file_modified_date ||
                request.include_directory_modified_date)
            .accessed_date(
                request.include_file_accessed_date ||
                request.include_directory_accessed_date));

    std::size_t page_used_bytes = 0;
    bool page_full = false;
    std::vector<std::int64_t> next_usns = start_usns;
    std::size_t total_raw_events = 0;

    for(std::size_t vol_idx = 0; vol_idx < volumes.size(); ++vol_idx) {
      if(page_full) {
        break;
      }

      OpenedVolume& vol = volumes[vol_idx];
      std::int64_t const vol_end = vol.parser.end_id();
      if(start_usns[vol_idx] >= vol_end) {
        next_usns[vol_idx] = vol_end;
        continue;
      }

      std::vector<ntfs::UsnRecord> raw_records;
      SimpleDirResolver pre_resolver(vol.parser.volume().handle(), vol.dos_root);

      try {
        ntfs::UsnReader reader(vol.parser, start_usns[vol_idx], vol_end);
        std::vector<ntfs::UsnRecord> chunk;
        chunk.reserve(512);
        std::unordered_set<std::uint64_t> awaiting_rename_ids;
        bool stopped_early = false;

        while(!stopped_early) {
          chunk.clear();
          auto const read_status = reader.read(chunk);
          if(chunk.empty()) {
            next_usns[vol_idx] = vol_end;
            break;
          }

          for(std::size_t i = 0; i < chunk.size(); ++i) {
            ntfs::UsnRecord& rec = chunk[i];
            if((rec.mft_id < kFirstUserMftId && rec.mft_id != kNtfsRootMftId) ||
               rec.parent_mft_id == kNtfsExtendMftId) {
              continue;
            }

            // Estimate whether this record falls under watched roots so
            // background system activity elsewhere on C:\ does not consume
            // page budget.
            bool relevant = false;
            if(auto const pdir = pre_resolver.resolve(rec.parent_file_id)) {
              std::string const candidate = join_win_path(*pdir, rec.name);
              relevant = watched.contains_without_stat(candidate);
            }
            else {
              // Deleted parent directory in the batch: keep and account for it.
              relevant = true;
            }

            if(daily::any(rec.reason & ntfs::UsnReason::RenameOldName) &&
               daily::empty(rec.reason & ntfs::UsnReason::RenameNewName)) {
              awaiting_rename_ids.insert(rec.file_id);
            }

            std::size_t const cost = relevant ? (rec.name.size() +
                                                 EventPage::kOverheadBytes)
                                              : 0;
            if(relevant && page_used_bytes > 0 &&
               page_used_bytes + cost > page_bytes_ &&
               awaiting_rename_ids.empty()) {
              // Leave rec and everything after it for the next page.
              next_usns[vol_idx] = rec.usn;
              page_full = true;
              stopped_early = true;
              break;
            }

            if(daily::any(
                   rec.reason & (ntfs::UsnReason::RenameNewName |
                                 ntfs::UsnReason::FileDelete))) {
              awaiting_rename_ids.erase(rec.file_id);
            }

            page_used_bytes += cost;
            raw_records.push_back(std::move(rec));

            // If this record already pushed page_used_bytes >= page_bytes_ and
            // we are not mid-rename, peek for the next unread USN so small
            // page budgets (e.g. page_bytes_ == 1) stop right after the first
            // relevant event.
            if(page_used_bytes >= page_bytes_ && awaiting_rename_ids.empty()) {
              if(i + 1 < chunk.size()) {
                next_usns[vol_idx] = chunk[i + 1].usn;
                page_full = true;
                stopped_early = true;
                break;
              }
              if(read_status == ntfs::UsnReader::NotFinished) {
                std::vector<ntfs::UsnRecord> peek;
                peek.reserve(1);
                (void)reader.read(peek);
                if(!peek.empty()) {
                  next_usns[vol_idx] = peek.front().usn;
                  page_full = true;
                  stopped_early = true;
                  break;
                }
              }
            }
          }

          if(!stopped_early && read_status == ntfs::UsnReader::Finished) {
            next_usns[vol_idx] = vol_end;
            break;
          }
        }
      }
      catch(ntfs::UsnJournalTrimmedError const&) {
        response.changes.clear();
        response.header.error_code = ChangesSinceHeader::ErrorCode::SinceTooOld;
        vol.parser.update_usn_range();
        response.header.server_first_change_id = static_cast<std::uint64_t>(
            vol.parser.begin_id());
        response.footer.last_change_id = make_checkpoint(volumes);
        return Status::ok_status();
      }
      catch(std::exception const& ex) {
        return {StatusCode::Internal, ex.what()};
      }

      total_raw_events += raw_records.size();
      if(raw_records.empty()) {
        continue;
      }

      append_volume_changes(
          vol.parser.volume().handle(),
          vol.dos_root,
          raw_records,
          pre_resolver.cache(),
          watched,
          request,
          stat_tool,
          response.changes);
    }

    response.footer.more = page_full;
    response.footer.last_change_id = store_checkpoint(volumes, next_usns);

    if(total_raw_events > 0) {
      VLOG(2) << "Read " << total_raw_events << " USN records after "
              << request.since << " up to " << response.footer.last_change_id
              << " as " << response.changes.size() << " changes in "
              << std::chrono::duration<double>(
                     std::chrono::steady_clock::now() - start)
                     .count()
              << "s" << (response.footer.more ? ", with more to come" : "");
    }

    return Status::ok_status();
  }

 private:
  using MultiCheckpoint = std::map<std::string, std::int64_t>;

  std::uint64_t make_checkpoint(std::vector<OpenedVolume> const& volumes) const {
    std::vector<std::int64_t> ends;
    ends.reserve(volumes.size());
    for(auto const& v : volumes) {
      ends.push_back(v.parser.end_id());
    }
    return store_checkpoint(volumes, ends);
  }

  std::uint64_t store_checkpoint(
      std::vector<OpenedVolume> const& volumes,
      std::vector<std::int64_t> const& usns) const {
    if(volumes.size() == 1) {
      return static_cast<std::uint64_t>(usns[0]);
    }
    MultiCheckpoint cp;
    for(std::size_t i = 0; i < volumes.size(); ++i) {
      cp[volumes[i].history_id] = usns[i];
    }
    std::scoped_lock const lock(mutex_);
    std::uint64_t const token = kMultiVolumeTokenBit | (++next_multi_token_);
    multi_checkpoints_.emplace(token, std::move(cp));
    // Bound memory growth from historical tokens.
    while(multi_checkpoints_.size() > 4096) {
      multi_checkpoints_.erase(multi_checkpoints_.begin());
    }
    return token;
  }

  bool resolve_start_usns(
      std::uint64_t since,
      std::vector<OpenedVolume> const& volumes,
      std::vector<std::int64_t>& out_usns) const {
    if(volumes.size() == 1) {
      if((since & kMultiVolumeTokenBit) != 0) {
        return false;
      }
      out_usns[0] = static_cast<std::int64_t>(since);
      return true;
    }
    if((since & kMultiVolumeTokenBit) == 0) {
      return false;
    }
    std::scoped_lock const lock(mutex_);
    auto const it = multi_checkpoints_.find(since);
    if(it == multi_checkpoints_.end()) {
      return false;
    }
    for(std::size_t i = 0; i < volumes.size(); ++i) {
      auto const vit = it->second.find(volumes[i].history_id);
      if(vit == it->second.end()) {
        return false;
      }
      out_usns[i] = vit->second;
    }
    return true;
  }

  std::size_t page_bytes_;
  mutable std::mutex mutex_;
  mutable std::uint64_t next_multi_token_ = 0;
  mutable std::map<std::uint64_t, MultiCheckpoint> multi_checkpoints_;
};

FsChangeReader::FsChangeReader(std::size_t page_bytes)
    : impl_(std::make_unique<Impl>(page_bytes)) {
}
FsChangeReader::~FsChangeReader() = default;
FsChangeReader::FsChangeReader(FsChangeReader&&) noexcept = default;
FsChangeReader& FsChangeReader::operator=(FsChangeReader&&) noexcept = default;

std::uint64_t FsChangeReader::get_current_change_id(
    std::vector<std::string> const& paths) const {
  return impl_->get_current_change_id(paths);
}

std::vector<std::string> FsChangeReader::history_ids(
    std::vector<std::string> const& paths) const {
  return impl_->history_ids(paths);
}

Status FsChangeReader::get_changes_since(
    RequestChangesSince const& request,
    ChangesSinceResponse& response) {
  return impl_->get_changes_since(request, response);
}

} // namespace fission_daemon
