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
#ifndef FISSION_UI_RECORDLISTCOLUMNS_HPP
#define FISSION_UI_RECORDLISTCOLUMNS_HPP
#pragma once

#include <array>
#include <optional>
#include <vector>

#include "fsdb/RecordAttribute.hpp"

namespace fission::ui {

// The attributes the record list can show, in their default order.
inline constexpr std::array kRecordListAttributes = {
    fsdb::RecordAttribute::Name,
    fsdb::RecordAttribute::Path,
    fsdb::RecordAttribute::Size,
    fsdb::RecordAttribute::ModifiedDate,
    fsdb::RecordAttribute::CreatedDate,
    fsdb::RecordAttribute::AccessedDate,
};

// One column of the record list, and whether it's shown.
struct RecordListColumn {
  fsdb::RecordAttribute attribute = fsdb::RecordAttribute::Name;
  bool visible = true;
  // In device independent pixels.
  int width = 100;

  friend bool operator==(RecordListColumn const&, RecordListColumn const&) = default;
};

// The columns of the record list in the order they're shown, including the
// hidden ones, so that a column shown again goes back where it was. Every
// attribute in kRecordListAttributes appears once, and at least one column
// is visible.
class RecordListLayout {
 public:
  static constexpr int kMinWidth = 20;

  // Every column, visible, in the default order and widths.
  RecordListLayout();
  // The columns given, made valid: unknown and repeated attributes are
  // dropped, missing ones are added at the end, hidden, widths are kept to at
  // least kMinWidth, and if none are visible the first is shown.
  explicit RecordListLayout(std::vector<RecordListColumn> const& columns);

  std::vector<RecordListColumn> const& columns() const {
    return columns_;
  }
  // The visible attributes, in order. A list column's position indexes this.
  std::vector<fsdb::RecordAttribute> visible() const;
  bool is_visible(fsdb::RecordAttribute attribute) const;
  // Where the attribute is among the visible columns, if it's visible.
  std::optional<long> position(fsdb::RecordAttribute attribute) const;

  // Hiding the last visible column does nothing, and returns false.
  bool set_visible(fsdb::RecordAttribute attribute, bool visible);
  void set_width(fsdb::RecordAttribute attribute, int width);

  friend bool operator==(RecordListLayout const&, RecordListLayout const&) = default;

 private:
  RecordListColumn* find(fsdb::RecordAttribute attribute);

  std::vector<RecordListColumn> columns_;
};

} // namespace fission::ui

#endif // FISSION_UI_RECORDLISTCOLUMNS_HPP
