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
#ifndef FISSION_UI_MEMORYCATEGORY_HPP
#define FISSION_UI_MEMORYCATEGORY_HPP
#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "daily/memory/AllocationCategory.hpp"

namespace fission::ui {

// The categories fission reports memory use under. Other is daily's default
// category, so it covers whatever is allocated with no scope pushed. Memory
// that isn't allocated through operator new or VirtualMemory, such as
// malloc, isn't charged to any of these.
enum class MemoryCategory : daily::AllocationCategory {
  Other = 0,
  // The database and everything that maintains it.
  Fsdb,
  // The views of the database and the list that presents them.
  RecordView,
  // The UI framework, and the UI thread by default.
  Ui,
};

inline constexpr std::array kMemoryCategories = {
    MemoryCategory::Fsdb,
    MemoryCategory::RecordView,
    MemoryCategory::Ui,
    MemoryCategory::Other,
};

constexpr std::string_view memory_category_name(MemoryCategory category) {
  switch(category) {
    case MemoryCategory::Other:
      return "other";
    case MemoryCategory::Fsdb:
      return "fsdb";
    case MemoryCategory::RecordView:
      return "record_view";
    case MemoryCategory::Ui:
      return "ui";
  }
  return "unknown";
}

// Charges memory allocated on this thread to category until destroyed.
class MemoryCategoryScope {
 public:
  explicit MemoryCategoryScope(MemoryCategory category)
      : scope_(static_cast<daily::AllocationCategory>(category)) {
  }

 private:
  daily::AllocationCategoryScope scope_;
};

// Heap and committed bytes charged to category.
inline std::int64_t memory_category_bytes(MemoryCategory category) {
  auto const usage = daily::allocation_category_usage(
      static_cast<daily::AllocationCategory>(category));
  return usage.heap + usage.committed;
}

} // namespace fission::ui

#endif // FISSION_UI_MEMORYCATEGORY_HPP
