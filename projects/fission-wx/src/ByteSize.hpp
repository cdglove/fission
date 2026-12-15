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
#ifndef FISSION_BYTESIZE_HPP
#define FISSION_BYTESIZE_HPP
#pragma once

#include <cstdint>

#include <wx/string.h>

// A size in bytes, in the largest IEC (1024-based) unit it's at least one of,
// e.g. "1.5 MiB".
// The number is formatted for the current wxUILocale.
wxString FormatByteSize(std::uint64_t bytes);

// A size in whole kibibytes (1024 bytes), rounded up, with the current
// wxUILocale's thousands separators, e.g. "1,234 KiB". Sizes in a column line
// up better in one unit than in the largest unit each is at least one of.
wxString FormatByteSizeInKiB(std::uint64_t bytes);

// How a list of sizes is shown: all in KiB, so that they line up, or each in
// the largest unit it's at least one of, so that they're short.
enum class ByteSizeScale {
  Kibibytes,
  LargestUnit,
};

wxString FormatByteSize(std::uint64_t bytes, ByteSizeScale scale);

#endif // FISSION_BYTESIZE_HPP
