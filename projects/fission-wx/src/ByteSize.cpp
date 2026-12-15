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
#include "ByteSize.hpp"

#include <wx/intl.h>
#include <wx/numformatter.h>

namespace {

wxString FormatCount(std::uint64_t n) {
  return wxNumberFormatter::ToString(
      static_cast<wxLongLong_t>(n),
      wxNumberFormatter::Style_WithThousandsSep);
}

wxString FormatFraction(double value, int precision) {
  return wxNumberFormatter::ToString(
      value,
      precision,
      wxNumberFormatter::Style_WithThousandsSep);
}

} // namespace

wxString FormatByteSize(std::uint64_t bytes) {
  constexpr double kKiB = 1024.0;
  constexpr double kMiB = kKiB * 1024.0;
  constexpr double kGiB = kMiB * 1024.0;
  if(bytes < 1024) {
    return wxString::Format(_("%s B"), FormatCount(bytes));
  }
  if(bytes < 1024ULL * 1024) {
    return wxString::Format(
        _("%s KiB"),
        FormatFraction(static_cast<double>(bytes) / kKiB, 1));
  }
  if(bytes < 1024ULL * 1024 * 1024) {
    return wxString::Format(
        _("%s MiB"),
        FormatFraction(static_cast<double>(bytes) / kMiB, 1));
  }
  return wxString::Format(
      _("%s GiB"),
      FormatFraction(static_cast<double>(bytes) / kGiB, 2));
}

wxString FormatByteSize(std::uint64_t bytes, ByteSizeScale scale) {
  switch(scale) {
    case ByteSizeScale::LargestUnit:
      return FormatByteSize(bytes);
    case ByteSizeScale::Kibibytes:
    default:
      return FormatByteSizeInKiB(bytes);
  }
}

wxString FormatByteSizeInKiB(std::uint64_t bytes) {
  // Round up, so that only empty files show as 0 KiB.
  return wxString::Format(_("%s KiB"), FormatCount((bytes + 1023) / 1024));
}
