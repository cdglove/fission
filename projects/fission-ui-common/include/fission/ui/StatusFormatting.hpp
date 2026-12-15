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
#ifndef FISSION_UI_STATUSFORMATTING_HPP
#define FISSION_UI_STATUSFORMATTING_HPP
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/IndexSettings.hpp"
#include "fission/ui/RecordListState.hpp"
#include "fission/ui/VolumeInformation.hpp"

namespace fission::ui {

struct MemoryStatusText {
  std::string summary;
  std::string tooltip;
};

std::string FormatSearchOptions(DatabaseOperator::FilterOptions const& options);
std::string FormatObjectCount(std::size_t filtered_count, std::size_t total_count);
std::string FormatSelectionStats(SelectionStats const& stats);
std::string FormatSearchDuration(std::optional<std::chrono::microseconds> duration);
MemoryStatusText FormatMemoryStatus(std::optional<std::uint64_t> total_bytes);
std::string FormatIndexMemoryEstimate(
    IndexSettings const& settings,
    std::uint64_t files,
    std::uint64_t directories);

char const* VolumeKindLabel(VolumeKind kind);
std::vector<std::size_t> OrderVolumesByKind(std::span<VolumeInformation const> volumes);

} // namespace fission::ui

#endif // FISSION_UI_STATUSFORMATTING_HPP
