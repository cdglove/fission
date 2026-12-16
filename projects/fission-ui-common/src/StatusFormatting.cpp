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
#include "fission/ui/StatusFormatting.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <numeric>

#include "fission/ui/Formatting.hpp"
#include "fission/ui/MemoryCategory.hpp"
#include "fission/ui/Utility.hpp"

namespace fission::ui {

std::string FormatSearchOptions(DatabaseOperator::FilterOptions const& options) {
  std::array<char, 32> buf = {};
  std::snprintf(
      buf.data(),
      buf.size(),
      "[%c %c %c %c %c]",
      options.files ? 'F' : '-',
      options.directories ? 'D' : '-',
      options.paths ? 'P' : '-',
      options.case_sensitive ? 'C' : '-',
      options.regex ? 'R' : '-');
  return buf.data();
}

std::string FormatObjectCount(std::size_t filtered_count, std::size_t total_count) {
  if(filtered_count == total_count) {
    return FormatCount(filtered_count) + " objects";
  }
  return FormatCount(filtered_count) + " / " + FormatCount(total_count) +
         " objects";
}

std::string FormatSelectionStats(SelectionStats const& stats) {
  if(stats.count <= 0) {
    return {};
  }
  std::string text = FormatCount(static_cast<std::uint64_t>(stats.count)) +
                     (stats.count == 1 ? " item selected" : " items selected");
  if(stats.items_with_size > 0) {
    text += " (" + FormatByteSize(stats.total_size) + ")";
  }
  return text;
}

std::string FormatSearchDuration(std::optional<std::chrono::microseconds> duration) {
  if(!duration) {
    return {};
  }
  double const seconds = std::chrono::duration<double>(*duration).count();
  std::array<char, 32> buf = {};
  std::snprintf(buf.data(), buf.size(), "%.3fs", seconds);
  return buf.data();
}

MemoryStatusText FormatMemoryStatus(std::optional<std::uint64_t> total_bytes) {
  MemoryStatusText result;
  if(!total_bytes) {
    return result;
  }

  auto const category_bytes = [](MemoryCategory category) {
    return static_cast<std::uint64_t>(
        std::max<std::int64_t>(memory_category_bytes(category), 0));
  };

  result.tooltip = "Memory: " + FormatByteSize(*total_bytes);
  std::uint64_t tracked = 0;
  for(MemoryCategory category : kMemoryCategories) {
    std::uint64_t const bytes = category_bytes(category);
    tracked += bytes;
    result.tooltip += '\n';
    result.tooltip += memory_category_name(category);
    result.tooltip += ": " + FormatByteSize(bytes);
  }
  std::uint64_t const untracked = *total_bytes > tracked ? *total_bytes - tracked
                                                         : 0;
  result.tooltip += "\nuntracked: " + FormatByteSize(untracked);

  result.summary = FormatByteSize(*total_bytes) + " (fsdb " +
                   FormatByteSize(category_bytes(MemoryCategory::Fsdb)) + ")";
  return result;
}

std::string FormatIndexMemoryEstimate(
    IndexSettings const& settings,
    std::uint64_t files,
    std::uint64_t directories) {
  auto const s = settings.normalised();
  auto const per_file = s.memory_bytes(1, 0);
  auto const per_dir = s.memory_bytes(0, 1);
  std::string text = "Memory used: " + std::to_string(per_file) +
                     " bytes per file and " + std::to_string(per_dir) +
                     " bytes per folder";
  if(files + directories > 0) {
    text += ", " + FormatByteSize(s.memory_bytes(files, directories)) +
            " for " + FormatCount(files) + " files and " +
            FormatCount(directories) + " folders.";
  }
  else {
    text += '.';
  }
  return text;
}

char const* VolumeKindLabel(VolumeKind kind) {
  switch(kind) {
    case VolumeKind::Internal:
      return "Internal";
    case VolumeKind::External:
      return "External";
    case VolumeKind::Network:
      return "Network share";
    case VolumeKind::CloudStorage:
      return "Cloud storage";
  }
  return "";
}

std::vector<std::size_t> OrderVolumesByKind(std::span<VolumeInformation const> volumes) {
  std::vector<std::size_t> order(volumes.size());
  std::ranges::iota(order, std::size_t{0});
  std::ranges::stable_sort(order, {}, [&](std::size_t i) {
    return util::to_underlying(volumes[i].kind());
  });
  return order;
}

} // namespace fission::ui
