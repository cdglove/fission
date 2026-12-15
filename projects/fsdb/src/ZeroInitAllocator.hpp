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
#ifndef FSDB_ZEROINITALLOCATOR_HPP
#define FSDB_ZEROINITALLOCATOR_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <cstring>
#include <type_traits>
#include <utility>

namespace fsdb {

// Allocates zeroed memory, and doesn't initialise elements that are
// trivially default constructible and constructed with no arguments, since
// zero is what value initialisation would make them. So a vector of them can
// be sized without writing each element twice.
template <typename T>
struct ZeroInitAllocator {
  using value_type = T;

  constexpr ZeroInitAllocator() noexcept = default;

  template <class U>
  // Allocators convert to the allocator of another type.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  constexpr ZeroInitAllocator(const ZeroInitAllocator<U>&) noexcept {
  }

  T* allocate(std::size_t n) {
    void* ret = ::operator new(n * sizeof(T));
    std::memset(ret, 0, n * sizeof(T));
    return static_cast<T*>(ret);
  }

  void deallocate(T* p, std::size_t) noexcept {
    ::operator delete(p);
  }

  template <typename U, typename... Args>
  void construct(U* p, Args&&... args) {
    if constexpr(sizeof...(Args) == 0) {
      if constexpr(std::is_trivially_default_constructible_v<U>) {
        // The memory is already zero.
        return;
      }
    }
    ::new(static_cast<void*>(p)) U(std::forward<Args>(args)...);
  }
};

// Every ZeroInitAllocator can free what another allocated.
template <class T, class U>
bool operator==(const ZeroInitAllocator<T>&, const ZeroInitAllocator<U>&) noexcept {
  return true;
}

template <class T, class U>
bool operator!=(const ZeroInitAllocator<T>&, const ZeroInitAllocator<U>&) noexcept {
  return false;
}

} // namespace fsdb

#endif // FSDB_ZEROINITALLOCATOR_HPP