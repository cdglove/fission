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
#ifndef FISSION_UI_RECORDLISTSTATE_HPP
#define FISSION_UI_RECORDLISTSTATE_HPP
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "fsdb/RecordAttribute.hpp"
#include "fsdb/SynchronisedDatabase.hpp"
#include "fsdb/View.hpp"

class RecordViewCache;

namespace fission::ui {

// Restoring more selected rows than this after the view changes isn't worth
// the time it takes.
inline constexpr long kMaxRestoredSelection = 1000;

// Dragging more selected rows than this out of the virtual list is skipped so
// an accidental select-all drag doesn't stall the UI.
inline constexpr long kMaxDragItems = 1000;

// Where the list scrolls to when its view is replaced.
enum class RecordListScrollTo {
  // The record that was at the top stays there, if it's in the view.
  SameRecord,
  // The first row, as after sorting, which is to see what comes first.
  Start,
};

// The rows currently shown in the list control (in display row order).
struct ShownRows {
  long top = -1;
  long focused = -1;
  std::vector<long> selected;
};

// Positions in the ascending view corresponding to the shown rows.
struct ShownPositions {
  std::optional<std::size_t> top;
  std::optional<std::size_t> focused;
  std::vector<std::size_t> selected;
};

// Aggregate selection statistics for the status bar.
struct SelectionStats {
  long count = 0;
  std::uint64_t total_size = 0;
  long items_with_size = 0;
};

// Maps between display row index and ascending view position.
std::size_t ToViewPosition(long row, std::size_t count, bool ascending);
long ToDisplayRow(std::size_t position, std::size_t count, bool ascending);

// Where the record at position is after an edit, or nullopt if removed.
std::optional<std::size_t> AfterViewEdit(std::size_t position, fsdb::ViewEdit const& edit);

// Computes the target positions to restore after the view is replaced.
// Must be called BEFORE updating cache to the new view, as it reads the old
// view's records from cache.
ShownPositions ComputeUpdatedPositions(
    ShownRows const& old_rows,
    RecordViewCache const& old_cache,
    fsdb::SynchronisedDatabase const& db,
    fsdb::SynchronisedView const& new_view,
    bool ascending,
    RecordListScrollTo scroll,
    std::size_t& out_count);

// Computes the target positions to restore after incremental edits.
ShownPositions ComputeChangedPositions(
    ShownRows const& old_rows,
    std::size_t old_count,
    bool ascending,
    fsdb::ViewChanges const& changes);

// Computes selection count and total known byte size for selected display rows.
SelectionStats ComputeSelectionStats(
    fsdb::SynchronisedDatabase const& db,
    fsdb::SynchronisedView const& view,
    bool ascending,
    std::span<long const> selected_rows);

// Display title for a record list column, e.g. "Date modified".
char const* ColumnTitle(fsdb::RecordAttribute attribute);

// Stable persistence key name for a record list column, e.g. "Modified".
char const* ColumnKeyName(fsdb::RecordAttribute attribute);

// Inverse of ColumnKeyName.
std::optional<fsdb::RecordAttribute> ColumnAttributeFromKey(std::string_view key);

} // namespace fission::ui

#endif // FISSION_UI_RECORDLISTSTATE_HPP
