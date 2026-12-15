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
#ifndef FISSION_UI_FORMATTING_HPP
#define FISSION_UI_FORMATTING_HPP
#pragma once

#include <cstdint>
#include <ctime>
#include <string>

namespace fission::ui {

// How a list of sizes is shown: all in KiB, so that they line up, or each in
// the largest unit it's at least one of, so that they're short.
enum class ByteSizeScale {
  Kibibytes,
  LargestUnit,
};

// Formats an integer with the user's locale thousands separators (UTF-8).
std::string FormatCount(std::uint64_t n);

// A size in bytes, in the largest IEC (1024-based) unit it's at least one of,
// e.g. "1.5 MiB", formatted for the user's locale (UTF-8).
std::string FormatByteSize(std::uint64_t bytes);

// A size in whole kibibytes (1024 bytes), rounded up, with thousands
// separators, e.g. "1,234 KiB" (UTF-8).
std::string FormatByteSizeInKiB(std::uint64_t bytes);

std::string FormatByteSize(std::uint64_t bytes, ByteSizeScale scale);

// Formats a timestamp using the user's locale short date and time formats
// (UTF-8).
std::string FormatTime(std::time_t t);

} // namespace fission::ui

#endif // FISSION_UI_FORMATTING_HPP
