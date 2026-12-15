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
#ifndef FSDB_TEST_ALLOCATIONTRACKER_HPP
#define FSDB_TEST_ALLOCATIONTRACKER_HPP
#pragma once

#include <cstddef>

// Tracks heap usage by replacing the global operator new and delete. Link
// AllocationTracker.cpp into an executable to enable it. Sizes are the bytes
// requested, not including allocator overhead or rounding.
class AllocationTracker {
 public:
  // Bytes currently allocated.
  static std::size_t live_bytes();

  // Highest value of live_bytes() since the last reset_peak().
  static std::size_t peak_bytes();

  // Sets the peak to the current live bytes.
  static void reset_peak();
};

// Measures heap usage from construction onwards. Resets the global peak, so
// scopes must not be nested.
class MemoryScope {
 public:
  MemoryScope()
      : start_(AllocationTracker::live_bytes()) {
    AllocationTracker::reset_peak();
  }

  // Bytes allocated and not yet freed since construction. Negative if more
  // was freed than allocated.
  std::ptrdiff_t net_bytes() const {
    return static_cast<std::ptrdiff_t>(AllocationTracker::live_bytes()) -
           static_cast<std::ptrdiff_t>(start_);
  }

  // Highest net_bytes() reached since construction.
  std::ptrdiff_t peak_bytes() const {
    return static_cast<std::ptrdiff_t>(AllocationTracker::peak_bytes()) -
           static_cast<std::ptrdiff_t>(start_);
  }

 private:
  std::size_t start_;
};

#endif // FSDB_TEST_ALLOCATIONTRACKER_HPP
