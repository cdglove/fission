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
#ifndef FSDB_ORDINAL_HPP
#define FSDB_ORDINAL_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <boost/core/noncopyable.hpp>
#include <cstddef>
#include <ranges>
#include <utility>
#include "daily/container/SegmentedSequence.hpp"
#include "fsdb/Record.hpp"

namespace fsdb {

namespace detail {
class ViewState;
} // namespace detail

// Every record in order of one attribute.
class Ordinal : boost::noncopyable {
 public:
  using ContainerType = daily::SegmentedSequence<Record>;
  using ViewType = std::ranges::subrange<ContainerType::const_iterator>;
  using SliceType = std::ranges::subrange<ContainerType::iterator>;

  Ordinal() = default;
  Ordinal(Ordinal&& other) noexcept
      : records_(std::move(other.records_))
      , active_(other.active_) {
  }

  Ordinal& operator=(Ordinal&& other) noexcept {
    records_ = std::move(other.records_);
    active_ = other.active_;
    return *this;
  }

  // An inactive ordinal isn't being maintained: it holds no records and
  // must not be updated. This is distinct from empty(), because an active
  // ordinal over an empty database is also empty.
  bool active() const {
    return active_;
  }

  bool empty() const {
    return records_.empty();
  }

  std::size_t size() const {
    return records_.size();
  }

  Record front() const {
    return records_.front();
  }

  Record back() const {
    return records_.back();
  }

  ContainerType::const_iterator begin() const {
    return records_.begin();
  }

  ContainerType::const_iterator cbegin() const {
    return records_.begin();
  }

  ContainerType::const_iterator end() const {
    return records_.end();
  }

  ContainerType::const_iterator cend() const {
    return records_.end();
  }

  ViewType records() const {
    return records_;
  }

  // Where the record is, which must be in the ordinal.
  virtual ContainerType::const_iterator find(Record rec) const = 0;

 protected:
  ~Ordinal() = default;

  void set_active(bool active) {
    active_ = active;
  }

  friend class Ordinals;
  friend class OrdinalSerialiser;
  // Views read the ordinal's records in place.
  friend class detail::ViewState;
  ContainerType records_;

 private:
  bool active_ = false;
};

} // namespace fsdb
#endif // FSDB_ORDINAL_HPP
