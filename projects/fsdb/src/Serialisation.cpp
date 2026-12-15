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
// The database's serialization, which is a separate library,
// fsdb::serialisation, so that the database library doesn't need
// Boost.Serialization.

#include <boost/archive/binary_iarchive.hpp>
#include <boost/archive/binary_oarchive.hpp>
#include <boost/serialization/array_wrapper.hpp>
#include <boost/serialization/collection_size_type.hpp>
#include <boost/serialization/split_member.hpp>
#include <boost/serialization/string.hpp>
#include <boost/serialization/unique_ptr.hpp>
#include <boost/serialization/vector.hpp>
#include <boost/serialization/version.hpp>
#include <boost/serialization/wrapper.hpp>
#include <cstdint>
#include <memory>
#include <vector>

#include "Access.hpp"
#include "Ordinals.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Exception.hpp"

namespace fsdb {

using detail::Access;

namespace detail {

namespace {
// Columns are written as Boost writes a std::vector of numbers, which is how
// they were kept before.
template <typename Ar, typename T>
void save_column(Ar& ar, daily::VirtualVector<T> const& column) {
  boost::serialization::collection_size_type const count(column.size());
  ar << count;
  if(count != 0) {
    ar << boost::serialization::make_array(column.data(), column.size());
  }
}

template <typename Ar, typename T>
void load_column(Ar& ar, daily::VirtualVector<T>& column) {
  boost::serialization::collection_size_type count;
  ar >> count;
  column.clear();
  column.resize(count);
  if(BOOST_SERIALIZATION_VECTOR_VERSIONED(ar.get_library_version())) {
    unsigned item_version = 0;
    ar >> item_version;
  }
  if(count != 0) {
    ar >> boost::serialization::make_array(column.data(), column.size());
  }
}
} // namespace

// The pool is written as it is, since the tables refer to names by where
// they are in it. Counts are worked out again from the records on loading.
template <typename Ar>
void NamePool::save(Ar& ar, unsigned /* version */) const {
  std::uint64_t const bytes = chars_.size();
  ar << bytes;
  ar.save_binary(chars_.data(), bytes);
}

template <typename Ar>
void NamePool::load(Ar& ar, unsigned /* version */) {
  std::uint64_t bytes = 0;
  ar >> bytes;
  if(bytes < kUnit || bytes % kUnit != 0 || bytes > chars_.max_size()) {
    FSDB_THROW_RUNTIME_ERROR() << "The database file's names are corrupt.";
  }
  reset();
  chars_.resize(bytes);
  ar.load_binary(chars_.data(), bytes);
  // Every name has to end inside the pool, so that walking them can't go
  // past it.
  for(NameId id = 0; id != id_end();) {
    if(id_end() - id < units(header(entry(id)).length)) {
      FSDB_THROW_RUNTIME_ERROR() << "The database file's names are corrupt.";
    }
    id = next(id);
  }
}

template <typename Ar>
void NamePool::serialize(Ar& ar, unsigned version) {
  boost::serialization::split_member(ar, *this, version);
}

template <typename Ar>
void Table::save(Ar& ar, unsigned /* version */) const {
  ar << columns_;
  ar << first_slot_;
  std::uint32_t const count = end_slot();
  ar << count;
  for(std::uint32_t slot = 0; slot < count; ++slot) {
    std::uint32_t const parent = Access::slot(parents_[slot]);
    ar << parent;
    ar << rows_[slot].name;
  }
  save_column(ar, sizes_);
  save_column(ar, created_);
  save_column(ar, accessed_);
  save_column(ar, modified_);
}

template <typename Ar>
void Table::load(Ar& ar, unsigned /* version */) {
  ar >> columns_;
  ar >> first_slot_;
  std::uint32_t count = 0;
  ar >> count;
  rows_.clear();
  rows_.resize(count);
  parents_.clear();
  parents_.resize(count);
  for(std::uint32_t slot = 0; slot < count; ++slot) {
    std::uint32_t parent = 0;
    ar >> parent;
    parents_[slot] = Access::directory(parent);
    ar >> rows_[slot].name;
    if(rows_[slot].name >= names_->id_end()) {
      FSDB_THROW_RUNTIME_ERROR() << "The database file's names are corrupt.";
    }
  }
  load_column(ar, sizes_);
  load_column(ar, created_);
  load_column(ar, accessed_);
  load_column(ar, modified_);
  rebuild_free_list();
}

template <typename Ar>
void Table::serialize(Ar& ar, unsigned version) {
  boost::serialization::split_member(ar, *this, version);
}

} // namespace detail

// Writes an ordinal's records as their ids.
class OrdinalSerialiser {
 public:
  explicit OrdinalSerialiser(Ordinal& ordinal)
      : ordinal_(ordinal.records_) {
  }

  template <typename Ar>
  void save(Ar& ar, unsigned /* version */) const {
    std::uint64_t const count = ordinal_.size();
    ar << count;
    for(Record rec : ordinal_) {
      std::uint32_t const raw = Access::raw(rec);
      ar << raw;
    }
  }

  template <typename Ar>
  void load(Ar& ar, unsigned /* version */) {
    std::uint64_t count = 0;
    ar >> count;
    ordinal_.clear();
    for(std::uint64_t i = 0; i < count; ++i) {
      std::uint32_t raw = 0;
      ar >> raw;
      ordinal_.push_back(Access::record_from_raw(raw));
    }
  }

  template <typename Ar>
  void serialize(Ar& ar, unsigned version) {
    boost::serialization::split_member(ar, *this, version);
  }

  Ordinal::ContainerType& ordinal_;
};
} // namespace fsdb

BOOST_CLASS_IS_WRAPPER(fsdb::OrdinalSerialiser);

namespace fsdb {
template <class Archive>
// Boost.Serialization finds it by argument-dependent lookup in fsdb, which
// doesn't look in anonymous namespaces.
// NOLINTNEXTLINE(misc-use-internal-linkage)
inline void save_construct_data(
    Archive& ar,
    fsdb::Ordinals const* ordinals,
    unsigned int /*file_version*/) {
  // save data required to construct instance
  ar << &ordinals->db();
  ar << ordinals->name().active();
  ar << ordinals->size().active();
  ar << ordinals->modified().active();
  ar << ordinals->created().active();
  ar << ordinals->accessed().active();
}

template <class Archive>
// Boost.Serialization finds it by argument-dependent lookup in fsdb, which
// doesn't look in anonymous namespaces.
// NOLINTNEXTLINE(misc-use-internal-linkage)
inline void load_construct_data(
    Archive& ar,
    fsdb::Ordinals* t,
    const unsigned int /*file_version*/) {
  fsdb::Database const* db = nullptr;
  bool track_name_ordinal = false;
  bool track_size_ordinal = false;
  bool track_modified_ordinal = false;
  bool track_created_ordinal = false;
  bool track_accessed_ordinal = false;

  ar >> db;
  ar >> track_name_ordinal;
  ar >> track_size_ordinal;
  ar >> track_modified_ordinal;
  ar >> track_created_ordinal;
  ar >> track_accessed_ordinal;
  std::construct_at(
      t,
      fsdb::OrdinalsCreationInfo(*db)
          .track_name_ordinal(track_name_ordinal)
          .track_size_ordinal(track_size_ordinal)
          .track_modified_ordinal(track_modified_ordinal)
          .track_created_ordinal(track_created_ordinal)
          .track_accessed_ordinal(track_accessed_ordinal));
}

template <typename Ar>
void Ordinals::serialize(Ar& ar, unsigned /*version*/) {
  // make_ordinal_serializer exists purely because
  // the archive needs a const object and constructing it inline
  // produces a non-const rvalue. That should probably be fixed in boost
  // serialization.
  // NOLINTNEXTLINE(readability-const-return-type)
  auto const make_ordinal_serializer = [](Ordinal& ordinal) -> const OrdinalSerialiser {
    return OrdinalSerialiser(ordinal);
  };
  ar& make_ordinal_serializer(name_);
  ar& make_ordinal_serializer(size_);
  ar& make_ordinal_serializer(created_);
  ar& make_ordinal_serializer(accessed_);
  ar& make_ordinal_serializer(modified_);
  ar& make_ordinal_serializer(path_);
}
} // namespace fsdb

// Increment when the type's serialization changes, and read the old version
// in its serialize function. OrdinalSerialiser is a wrapper, which has no
// version of its own, so changes to it are versioned by Ordinals. Database's
// version is seen by every caller, so it belongs in fsdb/Database.hpp.
BOOST_CLASS_VERSION(fsdb::Ordinals, 1);

namespace fsdb {

void Database::serialize(boost::archive::binary_oarchive& ar, unsigned /*version*/) {
  ar << *names_;
  ar << files_;
  ar << directories_;
  ar << ordinals_;
}

void Database::serialize(boost::archive::binary_iarchive& ar, unsigned version) {
  // Before version 1 records were stored without free slots, and ordinals
  // referred to them by their offsets in memory. Those files are rescanned
  // rather than converted.
  // Before version 2 each record held its own copy of its name.
  if(version < 2) {
    FSDB_THROW_RUNTIME_ERROR() << "The database file is from an older version.";
  }
  ar >> *names_;
  ar >> files_;
  ar >> directories_;
  // Each live record counts its name. A name nothing counts is dead. Every
  // record has to refer to the start of a name: an id inside one would read
  // its length from the characters of another.
  std::vector<char> starts(names_->id_end(), 0);
  for(detail::NameId id = 0; id != names_->id_end(); id = names_->next(id)) {
    starts[id] = 1;
  }
  names_->clear_counts();
  for(detail::Table const* table : {&files_, &directories_}) {
    for(std::uint32_t slot = 0; slot != table->end_slot(); ++slot) {
      detail::NameId const id = table->row(slot).name;
      if(!starts[id]) {
        FSDB_THROW_RUNTIME_ERROR() << "The database file's names are corrupt.";
      }
      if(slot >= table->first_slot() && table->live(slot)) {
        names_->add_count(id);
      }
    }
  }
  names_->finish_counting();
  BOOST_ASSERT(Access::names_counted(*this));
  ar >> ordinals_;
  notify_reset();
}

} // namespace fsdb
