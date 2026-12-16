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
#ifndef FSDB_COLUMNS_HPP
#define FSDB_COLUMNS_HPP
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>

#include <boost/stl_interfaces/iterator_interface.hpp>

#include "fsdb/RecordAttribute.hpp"

namespace boost::serialization {
class access;
} // namespace boost::serialization

namespace fsdb {

// A set of the optional columns a table can store: sizes and the three
// dates. Names and parents are always stored, so they aren't in it. Sets are
// made by combining the constants, as in Columns::Size | Columns::ModifiedDate,
// and iterate as the attributes their columns hold.
class Columns {
 public:
  static Columns const None;
  static Columns const Size;
  static Columns const CreatedDate;
  static Columns const AccessedDate;
  static Columns const ModifiedDate;
  static Columns const All;

  constexpr Columns() = default;

  // The column the attribute is stored in, which is none for the attributes
  // that are always stored.
  static constexpr Columns of(RecordAttribute attribute) {
    for(std::size_t i = 0; i < kAttributes.size(); ++i) {
      if(kAttributes[i] == attribute) {
        return Columns(static_cast<std::uint8_t>(1U << i));
      }
    }
    return {};
  }

  // These don't use the constants, which aren't defined until after the
  // class, so GCC won't let constexpr functions in it read them.
  constexpr bool has_size() const {
    return has(RecordAttribute::Size);
  }
  constexpr bool has_created() const {
    return has(RecordAttribute::CreatedDate);
  }
  constexpr bool has_accessed() const {
    return has(RecordAttribute::AccessedDate);
  }
  constexpr bool has_modified() const {
    return has(RecordAttribute::ModifiedDate);
  }
  // False for the attributes that are always stored, which aren't columns.
  constexpr bool has(RecordAttribute attribute) const {
    Columns const column = of(attribute);
    return !column.empty() && contains(column);
  }
  constexpr bool contains(Columns other) const {
    return (bits_ & other.bits_) == other.bits_;
  }
  constexpr bool empty() const {
    return bits_ == 0;
  }

  // Adds or removes the columns.
  constexpr Columns& set(Columns columns, bool on) {
    bits_ = on ? (bits_ | columns.bits_) : (bits_ & ~columns.bits_);
    return *this;
  }

  // Iterates the columns in the set as the attributes stored in them, in
  // the order of the constants.
  class iterator
      : public boost::stl_interfaces::iterator_interface<
            iterator,
            std::bidirectional_iterator_tag,
            RecordAttribute,
            RecordAttribute const&,
            RecordAttribute const*> {
    using base_type = boost::stl_interfaces::iterator_interface<
        iterator,
        std::bidirectional_iterator_tag,
        RecordAttribute,
        RecordAttribute const&,
        RecordAttribute const*>;

   public:
    constexpr iterator() = default;

    // A reference into kAttributes, which lives as long as the program, so
    // that the iterator is bidirectional to pre-C++20 algorithms too, which
    // require a reference.
    constexpr RecordAttribute const& operator*() const { // NOLINT(bugprone-derived-method-shadowing-base-method)
      return kAttributes[index_];
    }
    constexpr iterator& operator++() { // NOLINT(bugprone-derived-method-shadowing-base-method)
      do {
        ++index_;
      } while(index_ < kAttributes.size() && !present());
      return *this;
    }
    // There has to be a column before this one.
    constexpr iterator& operator--() { // NOLINT(bugprone-derived-method-shadowing-base-method)
      do {
        --index_;
      } while(!present());
      return *this;
    }
    using base_type::operator++;
    using base_type::operator--;

    friend constexpr bool operator==(iterator a, iterator b) {
      return a.index_ == b.index_;
    }

   private:
    friend class Columns;
    // At the first column at or after index.
    constexpr iterator(std::uint8_t bits, std::size_t index)
        : bits_(bits)
        , index_(index) {
      while(index_ < kAttributes.size() && !present()) {
        ++index_;
      }
    }
    constexpr bool present() const {
      return (bits_ & (1U << index_)) != 0;
    }

    std::uint8_t bits_ = 0;
    std::size_t index_ = kAttributes.size();
  };

  constexpr iterator begin() const {
    return {bits_, 0};
  }
  constexpr iterator end() const {
    return {bits_, kAttributes.size()};
  }

  // In either.
  friend constexpr Columns operator|(Columns a, Columns b) {
    return Columns(static_cast<std::uint8_t>(a.bits_ | b.bits_));
  }
  // In both.
  friend constexpr Columns operator&(Columns a, Columns b) {
    return Columns(static_cast<std::uint8_t>(a.bits_ & b.bits_));
  }
  // In a but not b.
  friend constexpr Columns operator-(Columns a, Columns b) {
    return Columns(static_cast<std::uint8_t>(a.bits_ & ~b.bits_));
  }
  constexpr Columns& operator|=(Columns other) {
    return *this = *this | other;
  }
  constexpr Columns& operator&=(Columns other) {
    return *this = *this & other;
  }
  constexpr Columns& operator-=(Columns other) {
    return *this = *this - other;
  }
  friend constexpr bool operator==(Columns, Columns) = default;

 private:
  // The attribute of each bit.
  static constexpr std::array kAttributes = {
      RecordAttribute::Size,
      RecordAttribute::CreatedDate,
      RecordAttribute::AccessedDate,
      RecordAttribute::ModifiedDate,
  };

  constexpr explicit Columns(std::uint8_t bits)
      : bits_(bits) {
  }

  // Written as the bools TableOptions wrote, in its order, so that files
  // saved before Columns replaced it still load.
  friend class boost::serialization::access;
  template <typename Ar>
  void serialize(Ar& ar, unsigned /* version */) {
    bool size = has_size();
    bool created = has_created();
    bool modified = has_modified();
    bool accessed = has_accessed();
    ar & size;
    ar & created;
    ar & modified;
    ar & accessed;
    set(Size, size).set(CreatedDate, created);
    set(ModifiedDate, modified).set(AccessedDate, accessed);
  }

  std::uint8_t bits_ = 0;
};

inline constexpr Columns Columns::None{};
inline constexpr Columns Columns::Size = Columns::of(RecordAttribute::Size);
inline constexpr Columns Columns::CreatedDate = Columns::of(
    RecordAttribute::CreatedDate);
inline constexpr Columns Columns::AccessedDate = Columns::of(
    RecordAttribute::AccessedDate);
inline constexpr Columns Columns::ModifiedDate = Columns::of(
    RecordAttribute::ModifiedDate);
inline constexpr Columns Columns::All = Columns::Size | Columns::CreatedDate |
                                        Columns::AccessedDate |
                                        Columns::ModifiedDate;

} // namespace fsdb

#endif // FSDB_COLUMNS_HPP
