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
#include "fission/ui/RecordListColumns.hpp"

#include <algorithm>

namespace fission::ui {

namespace {
int default_width(fsdb::RecordAttribute attribute) {
  switch(attribute) {
    case fsdb::RecordAttribute::Name:
      return 200;
    case fsdb::RecordAttribute::Path:
      return 400;
    case fsdb::RecordAttribute::Size:
      return 80;
    default:
      return 140;
  }
}

bool is_record_list_column(fsdb::RecordAttribute attribute) {
  return std::ranges::find(kRecordListAttributes, attribute) !=
         kRecordListAttributes.end();
}
} // namespace

RecordListLayout::RecordListLayout() {
  for(fsdb::RecordAttribute const a : kRecordListAttributes) {
    columns_.push_back(
        {.attribute = a, .visible = true, .width = default_width(a)});
  }
}

RecordListLayout::RecordListLayout(std::vector<RecordListColumn> const& columns) {
  for(RecordListColumn column : columns) {
    if(!is_record_list_column(column.attribute) || find(column.attribute)) {
      continue;
    }
    column.width = std::max(column.width, kMinWidth);
    columns_.push_back(column);
  }
  for(fsdb::RecordAttribute const a : kRecordListAttributes) {
    if(!find(a)) {
      columns_.push_back(
          {.attribute = a, .visible = false, .width = default_width(a)});
    }
  }
  if(std::ranges::none_of(columns_, &RecordListColumn::visible)) {
    columns_.front().visible = true;
  }
}

std::vector<fsdb::RecordAttribute> RecordListLayout::visible() const {
  std::vector<fsdb::RecordAttribute> result;
  for(RecordListColumn const& column : columns_) {
    if(column.visible) {
      result.push_back(column.attribute);
    }
  }
  return result;
}

bool RecordListLayout::is_visible(fsdb::RecordAttribute attribute) const {
  return position(attribute).has_value();
}

std::optional<long> RecordListLayout::position(fsdb::RecordAttribute attribute) const {
  long index = 0;
  for(RecordListColumn const& column : columns_) {
    if(!column.visible) {
      continue;
    }
    if(column.attribute == attribute) {
      return index;
    }
    ++index;
  }
  return std::nullopt;
}

bool RecordListLayout::set_visible(fsdb::RecordAttribute attribute, bool visible) {
  RecordListColumn* column = find(attribute);
  if(!column) {
    return false;
  }
  if(!visible && column->visible && this->visible().size() == 1) {
    return false;
  }
  column->visible = visible;
  return true;
}

void RecordListLayout::set_width(fsdb::RecordAttribute attribute, int width) {
  if(RecordListColumn* column = find(attribute)) {
    column->width = std::max(width, kMinWidth);
  }
}

RecordListColumn* RecordListLayout::find(fsdb::RecordAttribute attribute) {
  auto const it = std::ranges::find(columns_, attribute, &RecordListColumn::attribute);
  return it == columns_.end() ? nullptr : std::addressof(*it);
}

} // namespace fission::ui
