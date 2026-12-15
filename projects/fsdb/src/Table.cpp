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
#include "fsdb/detail/Table.hpp"

#include <array>
#include <boost/assert.hpp>
#include <cstddef>
#include <iterator>
#include <limits>
#include <utility>

namespace fsdb::detail {

namespace {
constexpr std::uint32_t kMaxSlots = std::numeric_limits<std::uint32_t>::max() >> 1;

// The element sizes of what each table keeps, in the order they're laid out:
// the rows, the parents, then the size, created, accessed and modified
// columns. Each has a range for both tables. TableMemory::regions hands them
// out in this order, and the reservation is their total, so the two can't
// disagree.
constexpr std::array kElementSizes = {
    sizeof(Row),
    sizeof(Directory),
    sizeof(std::uint64_t),
    sizeof(std::time_t),
    sizeof(std::time_t),
    sizeof(std::time_t)};

constexpr std::size_t table_memory_bytes() {
  std::size_t total = 0;
  for(std::size_t size : kElementSizes) {
    total += 2 * TableMemory::kSlots * size;
  }
  return total;
}

template <typename T>
void compact_column(daily::VirtualVector<T>& column, std::vector<std::uint32_t> const& to) {
  if(column.empty()) {
    return;
  }
  for(std::size_t slot = 0; slot < to.size(); ++slot) {
    if(to[slot] != 0 || slot == 0) {
      column[to[slot]] = column[slot];
    }
  }
}
} // namespace

TableMemory::TableMemory()
    : memory_(table_memory_bytes()) {
}

TableMemory::TableMemory(TableMemory&& other) noexcept
    : memory_(std::move(other.memory_)) {
}

TableMemory& TableMemory::operator=(TableMemory&& other) noexcept {
  memory_ = std::move(other.memory_);
  return *this;
}

TableRegions TableMemory::regions(std::size_t half) const {
  std::size_t offset = 0;
  std::size_t index = 0;
  auto const next = [&] {
    std::size_t const bytes = kSlots * kElementSizes[index++];
    daily::VirtualRegion const region = memory_.region(offset + half * bytes, bytes);
    offset += 2 * bytes;
    return region;
  };
  TableRegions regions;
  regions.rows = next();
  regions.parents = next();
  regions.sizes = next();
  regions.created = next();
  regions.accessed = next();
  regions.modified = next();
  BOOST_ASSERT(index == std::size(kElementSizes));
  BOOST_ASSERT(offset == memory_.size());
  return regions;
}

Table::Table(
    TableRegions const& regions,
    NamePool& names,
    Columns columns,
    std::uint32_t reserved_slots,
    Sizes sizes)
    : names_(&names)
    , name_base_(names.base())
    , rows_(regions.rows)
    , parents_(regions.parents)
    , sizes_(regions.sizes)
    , created_(regions.created)
    , accessed_(regions.accessed)
    , modified_(regions.modified)
    , columns_(columns)
    , first_slot_(reserved_slots)
    , sizes_source_(sizes) {
  BOOST_ASSERT(reserved_slots >= 1);
  for(std::uint32_t slot = 0; slot < reserved_slots; ++slot) {
    rows_.emplace_back();
    parents_.emplace_back();
    place(slot, RecordProperties("").size(0).created(0).accessed(0).modified(0));
  }
}

Table::Table(Table&& other) noexcept
    : names_(other.names_)
    , name_base_(other.name_base_)
    , rows_(std::move(other.rows_))
    , parents_(std::move(other.parents_))
    , free_(std::move(other.free_))
    , sizes_(std::move(other.sizes_))
    , created_(std::move(other.created_))
    , accessed_(std::move(other.accessed_))
    , modified_(std::move(other.modified_))
    , columns_(other.columns_)
    , first_slot_(other.first_slot_)
    , sizes_source_(other.sizes_source_) {
}

Table& Table::operator=(Table&& other) noexcept {
  names_ = other.names_;
  name_base_ = other.name_base_;
  rows_ = std::move(other.rows_);
  parents_ = std::move(other.parents_);
  free_ = std::move(other.free_);
  sizes_ = std::move(other.sizes_);
  created_ = std::move(other.created_);
  accessed_ = std::move(other.accessed_);
  modified_ = std::move(other.modified_);
  columns_ = other.columns_;
  first_slot_ = other.first_slot_;
  sizes_source_ = other.sizes_source_;
  return *this;
}

void Table::place(std::uint32_t slot, RecordProperties const& props) {
  auto const put = [slot](auto& column, bool included, auto value) {
    if(!included) {
      return;
    }
    if(slot == column.size()) {
      column.push_back(value);
    }
    else {
      column[slot] = value;
    }
  };
  BOOST_ASSERT(
      !columns_.has_size() || props.has_size() || sizes_source_ == Sizes::Computed);
  BOOST_ASSERT(!columns_.has_created() || props.has_created());
  BOOST_ASSERT(!columns_.has_accessed() || props.has_accessed());
  BOOST_ASSERT(!columns_.has_modified() || props.has_modified());
  put(sizes_, columns_.has_size(), props.size().value_or(0));
  put(created_, columns_.has_created(), props.created().value_or(0));
  put(accessed_, columns_.has_accessed(), props.accessed().value_or(0));
  put(modified_, columns_.has_modified(), props.modified().value_or(0));
}

std::uint32_t Table::insert(Directory parent, RecordProperties const& props) {
  BOOST_ASSERT(parent);
  if(free_.empty() && rows_.size() == kMaxSlots) {
    return 0;
  }
  NameId const name = names_->intern(props.name());
  if(name == NamePool::kNoRoom) {
    return 0;
  }
  std::uint32_t slot;
  if(!free_.empty()) {
    slot = free_.back();
    free_.pop_back();
    rows_[slot].name = name;
  }
  else {
    slot = static_cast<std::uint32_t>(rows_.size());
    rows_.push_back({name});
    parents_.emplace_back();
  }
  parents_[slot] = parent;
  place(slot, props);
  return slot;
}

bool Table::rename(std::uint32_t slot, StringView name) {
  BOOST_ASSERT(live(slot));
  // Interning first means that renaming to the same name only counts it up
  // and down again, and that a name that's a view of the pool, even of this
  // record's own name, is still there while it's copied.
  NameId const id = names_->intern(name);
  if(id == NamePool::kNoRoom) {
    return false;
  }
  names_->release(std::exchange(rows_[slot].name, id));
  return true;
}

void Table::rename_all(std::vector<NameId> const& ids) {
  for(Row& row : rows_) {
    row.name = ids[row.name];
  }
}

void Table::erase(std::uint32_t slot) {
  BOOST_ASSERT(live(slot));
  names_->release(rows_[slot].name);
  rows_[slot] = Row();
  parents_[slot] = Directory();
  if(slot + 1 == rows_.size()) {
    // The last slot can go, along with any free ones it leaves at the end, so
    // that a table that's added to and removed from at the end doesn't grow
    // a free list.
    rows_.pop_back();
    parents_.pop_back();
    while(rows_.size() > first_slot_ && !parents_.back()) {
      rows_.pop_back();
      parents_.pop_back();
    }
    std::erase_if(free_, [this](std::uint32_t s) { return s >= rows_.size(); });
    auto const shrink = [this](auto& column) {
      if(!column.empty()) {
        column.resize(rows_.size());
      }
    };
    shrink(sizes_);
    shrink(created_);
    shrink(accessed_);
    shrink(modified_);
  }
  else {
    free_.push_back(slot);
  }
}

std::vector<std::uint32_t> Table::compact() {
  std::vector<std::uint32_t> to(rows_.size(), 0);
  std::uint32_t next = 0;
  for(std::uint32_t slot = 0; slot < rows_.size(); ++slot) {
    if(slot < first_slot_ || parents_[slot]) {
      to[slot] = next++;
    }
  }
  for(std::uint32_t slot = 0; slot < rows_.size(); ++slot) {
    if(slot < first_slot_ || parents_[slot]) {
      if(to[slot] != slot) {
        rows_[to[slot]] = rows_[slot];
        parents_[to[slot]] = parents_[slot];
      }
    }
  }
  rows_.resize(next);
  parents_.resize(next);
  compact_column(sizes_, to);
  compact_column(created_, to);
  compact_column(accessed_, to);
  compact_column(modified_, to);
  auto const shrink = [next](auto& column) {
    if(!column.empty()) {
      column.resize(next);
    }
  };
  shrink(sizes_);
  shrink(created_);
  shrink(accessed_);
  shrink(modified_);
  free_.clear();
  return to;
}

void Table::shrink_to_fit() {
  rows_.shrink_to_fit();
  parents_.shrink_to_fit();
  free_.shrink_to_fit();
  sizes_.shrink_to_fit();
  created_.shrink_to_fit();
  accessed_.shrink_to_fit();
  modified_.shrink_to_fit();
}

void Table::remove_columns(Columns columns) {
  auto const remove = [](auto& column) {
    column.clear();
    column.shrink_to_fit();
  };
  columns &= columns_;
  if(columns.has_size()) {
    remove(sizes_);
  }
  if(columns.has_created()) {
    remove(created_);
  }
  if(columns.has_accessed()) {
    remove(accessed_);
  }
  if(columns.has_modified()) {
    remove(modified_);
  }
  columns_ -= columns;
}

void Table::rebuild_free_list() {
  free_.clear();
  for(std::uint32_t slot = first_slot_; slot < rows_.size(); ++slot) {
    if(!parents_[slot]) {
      free_.push_back(slot);
    }
  }
}

} // namespace fsdb::detail
