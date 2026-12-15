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
#ifndef FSDB_DETAIL_CASEFOLD_HPP
#define FSDB_DETAIL_CASEFOLD_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace fsdb::detail {

// The byte with ASCII lower case letters made upper case, and every other
// byte unchanged. Unlike std::toupper this doesn't depend on the locale or on
// whether char is signed, and it's defined for the bytes of UTF-8 sequences,
// which it leaves alone. Folding to upper case keeps '_' and the other
// characters between 'Z' and 'a' after the letters.
constexpr unsigned char fold_case(char c) {
  auto const u = static_cast<unsigned char>(c);
  return (u >= 'a' && u <= 'z') ? static_cast<unsigned char>(u - ('a' - 'A')) : u;
}

// fold_case of each byte of s.
inline std::string fold_case(StringView s) {
  std::string ret;
  ret.reserve(s.size());
  for(char c : s) {
    ret.push_back(static_cast<char>(fold_case(c)));
  }
  return ret;
}

namespace case_fold {

// fold_case as a lookup, which is cheaper than its comparisons in a loop.
inline constexpr std::array<unsigned char, 256> kTable = [] {
  std::array<unsigned char, 256> table{};
  for(std::size_t i = 0; i < table.size(); ++i) {
    table[i] = fold_case(static_cast<char>(i));
  }
  return table;
}();

inline constexpr std::uint64_t kOnes = 0x0101010101010101ULL;
inline constexpr std::uint64_t kLow7 = 0x7F7F7F7F7F7F7F7FULL;
inline constexpr std::uint64_t kHigh = 0x8080808080808080ULL;

// The eight bytes at p, which needn't be aligned.
inline std::uint64_t load8(unsigned char const* p) {
  std::uint64_t v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}

// fold_case of each byte of x. Adding to the low seven bits of a byte can't
// carry into the next byte, and sets the byte's high bit where the sum passes
// 0x7F, so ge_a and gt_z flag bytes that are at least 'a' and more than 'z'.
// Bytes with the high bit set are never letters.
inline std::uint64_t fold8(std::uint64_t x) {
  std::uint64_t const low = x & kLow7;
  std::uint64_t const ge_a = low + kOnes * (0x80 - 'a');
  std::uint64_t const gt_z = low + kOnes * (0x7F - 'z');
  std::uint64_t const lower = ge_a & ~gt_z & ~x & kHigh;
  return x - (lower >> 2);
}

// The high bit of each byte of y that is zero, and no others.
inline std::uint64_t zero_bytes(std::uint64_t y) {
  return ~(((y & kLow7) + kLow7) | y | kLow7);
}

} // namespace case_fold

// Whether name contains folded_term ignoring the case of ASCII letters, where
// folded_term has already been through fold_case.
//
// A position can only match if its first and last bytes match the first and
// last bytes of the term, which few positions do, so only those positions
// compare the rest. Eight positions are checked at a time by folding and
// comparing eight bytes at once.
inline bool contains_folded(StringView name, StringView folded_term) {
  using namespace case_fold;
  std::size_t const m = folded_term.size();
  if(m == 0) {
    return true;
  }
  if(name.size() < m) {
    return false;
  }

  auto const* n = reinterpret_cast<unsigned char const*>(name.data());
  auto const* t = reinterpret_cast<unsigned char const*>(folded_term.data());
  unsigned char const first = t[0];
  unsigned char const last = t[m - 1];
  auto const middle_matches = [&](unsigned char const* p) {
    for(std::size_t j = 1; j + 1 < m; ++j) {
      if(kTable[p[j]] != t[j]) {
        return false;
      }
    }
    return true;
  };

  std::size_t const positions = name.size() - m + 1;
  std::size_t i = 0;
  // The lowest set bit has to be the first position, so this relies on
  // little endian loads.
  if constexpr(std::endian::native == std::endian::little) {
    std::uint64_t const firsts = kOnes * first;
    std::uint64_t const lasts = kOnes * last;
    // Both loads stay inside the name: the second ends at i + 7 + m - 1,
    // which is before name.size() while i + 8 <= positions.
    for(; i + 8 <= positions; i += 8) {
      std::uint64_t candidates = zero_bytes(fold8(load8(n + i)) ^ firsts) &
                                 zero_bytes(fold8(load8(n + i + m - 1)) ^ lasts);
      while(candidates) {
        if(middle_matches(n + i + std::countr_zero(candidates) / 8)) {
          return true;
        }
        candidates &= candidates - 1;
      }
    }
  }

  for(; i < positions; ++i) {
    if(kTable[n[i]] == first && kTable[n[i + m - 1]] == last &&
       middle_matches(n + i)) {
      return true;
    }
  }
  return false;
}

} // namespace fsdb::detail

#endif // FSDB_DETAIL_CASEFOLD_HPP
