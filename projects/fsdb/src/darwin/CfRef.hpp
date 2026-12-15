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
#ifndef FSDB_DARWIN_CREF_HPP
#define FSDB_DARWIN_CREF_HPP
#pragma once

namespace fsdb {
// Owns a reference to a Core Foundation object, and releases it when
// destroyed or given another.
template <typename T>
class CfRef {
 public:
  // Converts implicitly, as smart pointers do from nullptr.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  CfRef(std::nullptr_t)
      : t_(nullptr) {
  }
  // Takes ownership of what a Create or Copy function returns.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  CfRef(T t)
      : t_(t) {
  }
  CfRef& operator=(T t) {
    if(t_ && t_ != t) {
      CFRelease(t_);
    }
    t_ = t;
    return *this;
  }

  ~CfRef() {
    if(t_) {
      CFRelease(t_);
    }
  }
  CfRef(CfRef const&) = delete;
  CfRef(CfRef&&) = delete;
  CfRef operator=(CfRef const&) = delete;
  CfRef operator=(CfRef&&) = delete;
  // Converts to the reference, to pass to Core Foundation functions.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  operator T&() {
    return t_;
  }

  // Converts to the reference, to pass to Core Foundation functions.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  operator T const&() const {
    return t_;
  }

  T t_ = nullptr;
};
} // namespace fsdb

#endif // FSDB_DARWIN_CREF_HPP