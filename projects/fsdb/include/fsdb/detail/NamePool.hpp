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
#ifndef FSDB_DETAIL_NAMEPOOL_HPP
#define FSDB_DETAIL_NAMEPOOL_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <boost/assert.hpp>
#include <boost/core/noncopyable.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "daily/container/VirtualVector.hpp"
#include "daily/memory/VirtualMemory.hpp"

namespace boost::serialization {
class access;
} // namespace boost::serialization

namespace fsdb::detail {

// Which name a record has, in its database's NamePool: where the name is in
// the pool, in units of NamePool::kUnit bytes.
using NameId = std::uint32_t;

// Every distinct name in a database, each kept once however many records
// have it. Filesystems repeat names a lot: on one home directory of 7.7M
// records, 14% of names were distinct.
//
// Names are kept back to back in reserved memory that grows in place, so
// adding names doesn't move them. Each starts on a kUnit boundary with a
// header of how many records have it and how long it is, followed by its
// characters. A name's id is where it starts, so reading a name is one load
// from the pool, with its length beside it.
//
// A name with no records is dead: it can't be found any more, but it stays
// where it is, so views of it stay valid, until compact() moves the live
// names down over the dead ones. That changes their ids.
class NamePool : boost::noncopyable {
 public:
  // Names start on boundaries of this many bytes, so that a 32-bit id can
  // reach 32GiB of them.
  static constexpr std::size_t kUnit = 8;
  // Id 0 is the empty name, which reserved and free slots have. It isn't
  // counted, and is never dead.
  static constexpr NameId kEmpty = 0;
  // What intern returns when there's no room for the name.
  static constexpr NameId kNoRoom = ~NameId{0};
  // The longest name a pool keeps. Filesystems allow 255 characters, which
  // is at most about 1KB of UTF-8.
  static constexpr std::size_t kMaxLength = 0xFFFF;
  // The most room there can be, which is as far as ids reach. That's about
  // 1,200 times the distinct names of the home directory above.
  static constexpr std::size_t kMaxCapacity = (std::size_t{1} << 32) * kUnit;

  explicit NamePool(std::size_t capacity = kMaxCapacity);
  ~NamePool();

  StringView name(NameId id) const {
    return name_at(chars_.data(), id);
  }

  // Where the names start, which doesn't change for the life of the pool.
  // Code that reads many names keeps it, so that reading one is a load of
  // its id and a load of the name, rather than going through the pool for
  // where the names are first.
  char const* base() const {
    return chars_.data();
  }

  static StringView name_at(char const* base, NameId id) {
    char const* entry = base + static_cast<std::size_t>(id) * kUnit;
    return {entry + sizeof(Header), header(entry).length};
  }

  // Where the name is, without reading it, for loading it ahead of use.
  void const* location(NameId id) const {
    return entry(id);
  }

  // The id of the name, counting one more record with it. Returns kNoRoom if
  // the name is too long or the pool is out of room. The name may be a view
  // of this pool's own names.
  NameId intern(StringView name);

  // Counts one less record with the name.
  void release(NameId id);

  // The id of a live name, without counting it, or kNoRoom if there's none.
  NameId find(StringView name) const;

  // The number of records with the name.
  std::uint32_t count(NameId id) const {
    return header(entry(id)).count;
  }

  // One past the last id, for keeping something for each name in an array.
  // Ids are sparse: only those that start a name are used.
  NameId id_end() const {
    return static_cast<NameId>(chars_.size() / kUnit);
  }

  // The name after id, live or dead, or id_end().
  NameId next(NameId id) const {
    return id + units(header(entry(id)).length);
  }

  // The number of live names.
  std::size_t size() const {
    return live_;
  }

  // Bytes in the pool, live and dead, headers included.
  std::size_t byte_count() const {
    return chars_.size();
  }

  // Bytes of dead names, headers included.
  std::size_t dead_bytes() const {
    return dead_bytes_;
  }

  // Moves the live names down over the dead ones, and returns the new id of
  // each old one, indexed by old id. Dead names map to kEmpty.
  std::vector<NameId> compact();
  void shrink_to_fit();

  // For loading: sets every name's count to zero, so that the records can
  // count themselves again with add_count, then finish_counting makes the
  // names nothing counted dead.
  void clear_counts();
  void add_count(NameId id) {
    if(id != kEmpty) {
      ++header(entry(id)).count;
    }
  }
  void finish_counting();

 private:
  friend class boost::serialization::access;
  template <typename Ar>
  void save(Ar& ar, unsigned version) const;
  template <typename Ar>
  void load(Ar& ar, unsigned version);
  template <typename Ar>
  void serialize(Ar& ar, unsigned version);

  struct Header {
    std::uint32_t count;
    std::uint16_t length;
    std::uint16_t padding;
  };
  static_assert(sizeof(Header) == kUnit);

  struct Index;

  // The units a name of length characters takes, header included.
  static NameId units(std::size_t length) {
    return static_cast<NameId>(1 + (length + kUnit - 1) / kUnit);
  }

  char const* entry(NameId id) const {
    BOOST_ASSERT(id < id_end());
    return chars_.data() + static_cast<std::size_t>(id) * kUnit;
  }
  char* entry(NameId id) {
    BOOST_ASSERT(id < id_end());
    return chars_.data() + static_cast<std::size_t>(id) * kUnit;
  }

  // The header is read in place: entries start on kUnit boundaries in
  // memory that's page aligned, so it's suitably aligned.
  static Header const& header(char const* entry) {
    return *reinterpret_cast<Header const*>(entry);
  }
  static Header& header(char* entry) {
    return *reinterpret_cast<Header*>(entry);
  }

  void bury(NameId id);
  void reset();
  void rebuild_index();

  // Declared first, so that the characters in it go after it does.
  daily::VirtualMemory memory_;
  daily::VirtualVector<char> chars_;
  std::size_t live_ = 0;
  std::size_t dead_bytes_ = 0;
  // Live names by their characters.
  std::unique_ptr<Index> index_;
};

} // namespace fsdb::detail

#endif // FSDB_DETAIL_NAMEPOOL_HPP
