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
#include "AllocationTracker.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

namespace {

std::atomic<std::size_t> g_live_bytes{0};
std::atomic<std::size_t> g_peak_bytes{0};

// Every allocation is preceded by a header recording its size and the
// pointer returned by malloc, which differs from the allocation when extra
// alignment was requested. The header size keeps default allocations aligned
// to the same boundary malloc provides.
struct alignas(__STDCPP_DEFAULT_NEW_ALIGNMENT__) Header {
  void* raw;
  std::size_t size;
};

void* tracked_allocate(std::size_t size, std::size_t alignment) noexcept {
  alignment = std::max(alignment, alignof(Header));
  std::size_t const padding = alignment > alignof(Header) ? alignment - 1 : 0;
  void* raw = std::malloc(sizeof(Header) + padding + size);
  if(!raw) {
    return nullptr;
  }

  auto* const after_header = static_cast<std::byte*>(raw) + sizeof(Header);
  auto const misalignment = reinterpret_cast<std::uintptr_t>(after_header) &
                            (alignment - 1);
  auto* const user = after_header +
                     (misalignment == 0 ? 0 : alignment - misalignment);
  auto* header = reinterpret_cast<Header*>(user) - 1;
  header->raw = raw;
  header->size = size;

  auto const live = g_live_bytes.fetch_add(size, std::memory_order_relaxed) + size;
  auto peak = g_peak_bytes.load(std::memory_order_relaxed);
  while(live > peak &&
        !g_peak_bytes.compare_exchange_weak(peak, live, std::memory_order_relaxed)) {
  }
  return user;
}

void tracked_free(void* ptr) noexcept {
  if(!ptr) {
    return;
  }
  auto* header = static_cast<Header*>(ptr) - 1;
  g_live_bytes.fetch_sub(header->size, std::memory_order_relaxed);
  std::free(header->raw);
}

void* allocate_or_throw(std::size_t size, std::size_t alignment) {
  // operator new must return a unique pointer for zero sized requests.
  void* ptr = tracked_allocate(size ? size : 1, alignment);
  if(!ptr) {
    throw std::bad_alloc();
  }
  return ptr;
}

} // namespace

std::size_t AllocationTracker::live_bytes() {
  return g_live_bytes.load(std::memory_order_relaxed);
}

std::size_t AllocationTracker::peak_bytes() {
  return g_peak_bytes.load(std::memory_order_relaxed);
}

void AllocationTracker::reset_peak() {
  g_peak_bytes.store(
      g_live_bytes.load(std::memory_order_relaxed),
      std::memory_order_relaxed);
}

// Replacement global allocation functions.

void* operator new(std::size_t size) {
  return allocate_or_throw(size, __STDCPP_DEFAULT_NEW_ALIGNMENT__);
}

void* operator new[](std::size_t size) {
  return allocate_or_throw(size, __STDCPP_DEFAULT_NEW_ALIGNMENT__);
}

void* operator new(std::size_t size, std::align_val_t alignment) {
  return allocate_or_throw(size, static_cast<std::size_t>(alignment));
}

void* operator new[](std::size_t size, std::align_val_t alignment) {
  return allocate_or_throw(size, static_cast<std::size_t>(alignment));
}

void* operator new(std::size_t size, std::nothrow_t const&) noexcept {
  return tracked_allocate(size ? size : 1, __STDCPP_DEFAULT_NEW_ALIGNMENT__);
}

void* operator new[](std::size_t size, std::nothrow_t const&) noexcept {
  return tracked_allocate(size ? size : 1, __STDCPP_DEFAULT_NEW_ALIGNMENT__);
}

void* operator new(
    std::size_t size,
    std::align_val_t alignment,
    std::nothrow_t const&) noexcept {
  return tracked_allocate(size ? size : 1, static_cast<std::size_t>(alignment));
}

void* operator new[](
    std::size_t size,
    std::align_val_t alignment,
    std::nothrow_t const&) noexcept {
  return tracked_allocate(size ? size : 1, static_cast<std::size_t>(alignment));
}

void operator delete(void* ptr) noexcept {
  tracked_free(ptr);
}

void operator delete[](void* ptr) noexcept {
  tracked_free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept {
  tracked_free(ptr);
}

void operator delete[](void* ptr, std::size_t) noexcept {
  tracked_free(ptr);
}

void operator delete(void* ptr, std::align_val_t) noexcept {
  tracked_free(ptr);
}

void operator delete[](void* ptr, std::align_val_t) noexcept {
  tracked_free(ptr);
}

void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept {
  tracked_free(ptr);
}

void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept {
  tracked_free(ptr);
}

void operator delete(void* ptr, std::nothrow_t const&) noexcept {
  tracked_free(ptr);
}

void operator delete[](void* ptr, std::nothrow_t const&) noexcept {
  tracked_free(ptr);
}

void operator delete(void* ptr, std::align_val_t, std::nothrow_t const&) noexcept {
  tracked_free(ptr);
}

void operator delete[](void* ptr, std::align_val_t, std::nothrow_t const&) noexcept {
  tracked_free(ptr);
}
