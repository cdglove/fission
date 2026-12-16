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
#include "fission/ui/RecordListState.hpp"

#include <algorithm>
#include <array>
#include <ranges>
#include <utility>

#include "fission/ui/RecordViewCache.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"

namespace fission::ui {

namespace {

struct ColumnInfo {
  fsdb::RecordAttribute attribute;
  char const* title;
  char const* key;
};

constexpr std::array kColumnInfos = {
    ColumnInfo{.attribute = fsdb::RecordAttribute::Name,
               .title = "Name",
               .key = "Name"},
    ColumnInfo{.attribute = fsdb::RecordAttribute::Path,
               .title = "Path",
               .key = "Path"},
    ColumnInfo{.attribute = fsdb::RecordAttribute::Size,
               .title = "Size",
               .key = "Size"},
    ColumnInfo{.attribute = fsdb::RecordAttribute::ModifiedDate,
               .title = "Date modified",
               .key = "Modified"},
    ColumnInfo{.attribute = fsdb::RecordAttribute::CreatedDate,
               .title = "Date created",
               .key = "Created"},
    ColumnInfo{.attribute = fsdb::RecordAttribute::AccessedDate,
               .title = "Date accessed",
               .key = "Accessed"},
};

} // namespace

std::size_t ToViewPosition(long row, std::size_t count, bool ascending) {
  return ascending ? static_cast<std::size_t>(row)
                   : count - 1 - static_cast<std::size_t>(row);
}

long ToDisplayRow(std::size_t position, std::size_t count, bool ascending) {
  return static_cast<long>(ascending ? position : count - 1 - position);
}

std::optional<std::size_t> AfterViewEdit(std::size_t position, fsdb::ViewEdit const& edit) {
  switch(edit.kind) {
    case fsdb::ViewEdit::Kind::Inserted:
      return edit.position <= position ? position + 1 : position;
    case fsdb::ViewEdit::Kind::Removed:
      if(edit.position == position) {
        return std::nullopt;
      }
      return edit.position < position ? position - 1 : position;
    case fsdb::ViewEdit::Kind::Updated:
      break;
  }
  return position;
}

ShownPositions ComputeUpdatedPositions(
    ShownRows const& old_rows,
    RecordViewCache const& old_cache,
    fsdb::SynchronisedDatabase const& db,
    fsdb::SynchronisedView const& new_view,
    bool ascending,
    RecordListScrollTo scroll,
    std::size_t& out_count) {
  auto const record_at = [&](long row) -> std::optional<fsdb::Record> {
    return row == -1 ? std::nullopt : old_cache.CachedRecord(row);
  };
  std::optional<fsdb::Record> const top = record_at(old_rows.top);
  std::optional<fsdb::Record> const focused = record_at(old_rows.focused);
  std::vector<fsdb::Record> selected;
  selected.reserve(old_rows.selected.size());
  for(long row : old_rows.selected) {
    if(auto rec = record_at(row)) {
      selected.push_back(*rec);
    }
  }

  ShownPositions shown;
  auto const reader = db.reader();
  fsdb::View const& view = new_view.get(reader);
  out_count = view.size();
  if(scroll == RecordListScrollTo::Start) {
    if(out_count > 0) {
      shown.top = ascending ? 0 : out_count - 1;
    }
  }
  else if(top) {
    shown.top = view.position(*top);
  }
  if(scroll == RecordListScrollTo::SameRecord && !shown.top &&
     old_rows.top != -1 && out_count > 0) {
    shown.top = ToViewPosition(
        std::min<long>(old_rows.top, static_cast<long>(out_count) - 1),
        out_count,
        ascending);
  }
  if(focused) {
    shown.focused = view.position(*focused);
  }
  for(fsdb::Record rec : selected) {
    if(auto at = view.position(rec)) {
      shown.selected.push_back(*at);
    }
  }
  return shown;
}

ShownPositions ComputeChangedPositions(
    ShownRows const& old_rows,
    std::size_t old_count,
    bool ascending,
    fsdb::ViewChanges const& changes) {
  ShownPositions shown;
  if(old_rows.top != -1 && old_count > 0) {
    shown.top = ToViewPosition(old_rows.top, old_count, ascending);
  }
  if(old_rows.focused != -1 && old_count > 0) {
    shown.focused = ToViewPosition(old_rows.focused, old_count, ascending);
  }
  for(long row : old_rows.selected) {
    if(row >= 0 && static_cast<std::size_t>(row) < old_count) {
      shown.selected.push_back(ToViewPosition(row, old_count, ascending));
    }
  }
  for(fsdb::ViewEdit const& edit : changes.edits) {
    if(shown.top) {
      shown.top = AfterViewEdit(*shown.top, edit).value_or(*shown.top);
    }
    if(shown.focused) {
      shown.focused = AfterViewEdit(*shown.focused, edit);
    }
    std::vector<std::size_t> kept;
    kept.reserve(shown.selected.size());
    for(std::size_t at : shown.selected) {
      if(auto moved = AfterViewEdit(at, edit)) {
        kept.push_back(*moved);
      }
    }
    shown.selected = std::move(kept);
  }
  return shown;
}

SelectionStats ComputeSelectionStats(
    fsdb::SynchronisedDatabase const& db,
    fsdb::SynchronisedView const& synchronised_view,
    bool ascending,
    std::span<long const> selected_rows) {
  SelectionStats stats;
  stats.count = static_cast<long>(selected_rows.size());
  if(selected_rows.empty()) {
    return stats;
  }

  auto const reader = db.reader();
  auto const& view = synchronised_view.get(reader);
  if(view.empty()) {
    return stats;
  }

  bool const has_file_size = reader->file_columns().has_size();
  bool const has_dir_size = reader->directory_columns().has_size();

  for(long row : selected_rows) {
    if(row >= 0 && static_cast<std::size_t>(row) < view.size()) {
      fsdb::Record rec;
      if(ascending) {
        rec = *(view.begin() + row);
      }
      else {
        auto reversed = view | std::views::reverse;
        rec = *(reversed.begin() + row);
      }
      if(rec.is_file() ? has_file_size : has_dir_size) {
        stats.total_size += rec.size(*reader);
        stats.items_with_size++;
      }
    }
  }
  return stats;
}

char const* ColumnTitle(fsdb::RecordAttribute attribute) {
  auto const it = std::ranges::find(kColumnInfos, attribute, &ColumnInfo::attribute);
  return it == kColumnInfos.end() ? "" : it->title;
}

char const* ColumnKeyName(fsdb::RecordAttribute attribute) {
  auto const it = std::ranges::find(kColumnInfos, attribute, &ColumnInfo::attribute);
  return it == kColumnInfos.end() ? nullptr : it->key;
}

std::optional<fsdb::RecordAttribute> ColumnAttributeFromKey(std::string_view key) {
  auto const it = std::ranges::find_if(kColumnInfos, [&](ColumnInfo const& ci) {
    return key == ci.key;
  });
  return it == kColumnInfos.end() ? std::nullopt : std::optional(it->attribute);
}

} // namespace fission::ui
