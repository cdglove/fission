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
#include "Ordinals.hpp"

#include <algorithm>
#include <boost/operators.hpp>
#include <compare>
#include <cstddef>
#include <functional>
#include <iterator>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

#include "daily/algorithm/ParallelSort.hpp"
#include "fsdb/Algorithm.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"

#include "Ancestry.hpp"
#include "OrdinalOrder.hpp"
#include "PathSort.hpp"
#include "RecordCompare.hpp"
#include "RecordKeys.hpp"

#if FSDB_ENABLE_INTEGRITY_CHECKS
#  include "absl/log/log.h"
#endif

namespace fsdb {

namespace {

// TieBrokenCompare for keyed records, used to sort records in bulk. It must
// order records exactly as TieBrokenCompare does, because the ordinal is
// searched with TieBrokenCompare afterwards.
template <typename Key>
class TieBrokenKeyOrder {
 public:
  TieBrokenKeyOrder(Key const& key, detail::Rows const& rows)
      : key_(&key)
      , rows_(&rows) {
  }

  bool operator()(
      detail::KeyedRecord<typename Key::Type> const& a,
      detail::KeyedRecord<typename Key::Type> const& b) const {
    auto const result = detail::compare_keyed(*key_, a, b);
    if(result != 0) {
      return result < 0;
    }
    // Files first, then by id, which within a table is the order of the rows.
    bool const file_a = rows_->is_file(a.row);
    bool const file_b = rows_->is_file(b.row);
    if(file_a != file_b) {
      return file_a;
    }
    return a.row < b.row;
  }

 private:
  Key const* key_;
  detail::Rows const* rows_;
};

} // namespace

namespace detail {

namespace {

// Calls emit with every record in the database, or just those added, in the
// order of the ordinal.
template <typename Comparison, typename Emit>
void sort_records_impl(
    Database const& db,
    AddedRecords const* only,
    Executor& executor,
    Emit&& emit) {
  std::size_t const count = only ? only->size(db) : db.record_count();
  if constexpr(detail::kHasKey<Comparison>) {
    using Key = detail::KeyFor<Comparison>;
    Key key{db};
    detail::Rows const rows(db);
    std::vector<detail::KeyedRecord<typename Key::Type>> keyed;
    // Walking the tables keeps each key lookup to one table, and the rows
    // are in order, so there's no need to load them ahead.
    auto add_typed = [&](auto h) { keyed.push_back({key(h), rows.row(h)}); };
    if(only) {
      keyed = detail::keyed_records(rows, key, only->reused());
      keyed.reserve(count);
      only->for_each(db, [&](auto h) {
        if constexpr(!std::is_same_v<decltype(h), Record>) {
          add_typed(h);
        }
      });
    }
    else {
      keyed.reserve(count);
      for(File file : db.files()) {
        add_typed(file);
      }
      for(Directory directory : db.directories()) {
        add_typed(directory);
      }
    }
    daily::parallel_sort(
        executor,
        keyed.begin(),
        keyed.end(),
        TieBrokenKeyOrder<Key>{key, rows});
    for(auto const& k : keyed) {
      emit(rows.record(k.row));
    }
  }
  else {
    std::vector<Record> records;
    records.reserve(count);
    if(only) {
      only->for_each(db, [&](auto h) { records.push_back(h); });
    }
    else {
      for(Record rec : db.records()) {
        records.push_back(rec);
      }
    }
    if constexpr(std::is_same_v<Comparison, RecordComparePath>) {
      detail::sort_by_path(db, records, executor);
    }
    else {
      OrderFor<Comparison> compare{db};
      daily::parallel_sort(executor, records.begin(), records.end(), compare);
    }
    for(Record rec : records) {
      emit(rec);
    }
  }
}

} // namespace

template <typename Comparison>
std::vector<Record>
sorted_records(Database const& db, AddedRecords const* only, Executor& executor) {
  std::vector<Record> records;
  records.reserve(only ? only->size(db) : db.record_count());
  sort_records_impl<Comparison>(db, only, executor, [&](Record rec) {
    records.push_back(rec);
  });
  return records;
}

template <typename Comparison>
void append_sorted_records(
    Database const& db,
    AddedRecords const* only,
    Executor& executor,
    Ordinal::ContainerType& out) {
  sort_records_impl<Comparison>(db, only, executor, [&](Record rec) {
    out.push_back(rec);
  });
}

template <typename Comparison>
void resort(Database const& db, Ordinal::ContainerType& records, Executor& executor) {
  if constexpr(detail::kHasKey<Comparison>) {
    // The keys are read into an array to sort, and the records written back
    // in their new order over the old.
    using Key = detail::KeyFor<Comparison>;
    Key key{db};
    detail::Rows const rows(db);
    auto keyed = detail::keyed_records(rows, key, records);
    daily::parallel_sort(
        executor,
        keyed.begin(),
        keyed.end(),
        TieBrokenKeyOrder<Key>{key, rows});
    auto out = records.begin();
    for(auto const& k : keyed) {
      *out++ = rows.record(k.row);
    }
  }
  else {
    // Sorting by path needs the records in an array.
    std::vector<Record> sorted(records.begin(), records.end());
    sort_by_path(db, sorted, executor);
    records.assign(sorted.begin(), sorted.end());
  }
}

template std::vector<Record> sorted_records<RecordCompareName>(
    Database const&,
    AddedRecords const*,
    Executor&);
template void append_sorted_records<RecordCompareName>(
    Database const&,
    AddedRecords const*,
    Executor&,
    Ordinal::ContainerType&);
template void resort<RecordCompareName>(Database const&, Ordinal::ContainerType&, Executor&);
template std::vector<Record> sorted_records<RecordCompareSize>(
    Database const&,
    AddedRecords const*,
    Executor&);
template void append_sorted_records<RecordCompareSize>(
    Database const&,
    AddedRecords const*,
    Executor&,
    Ordinal::ContainerType&);
template void resort<RecordCompareSize>(Database const&, Ordinal::ContainerType&, Executor&);
template std::vector<Record> sorted_records<RecordCompareCreatedDate>(
    Database const&,
    AddedRecords const*,
    Executor&);
template void append_sorted_records<RecordCompareCreatedDate>(
    Database const&,
    AddedRecords const*,
    Executor&,
    Ordinal::ContainerType&);
template void resort<RecordCompareCreatedDate>(
    Database const&,
    Ordinal::ContainerType&,
    Executor&);
template std::vector<Record> sorted_records<RecordCompareAccessedDate>(
    Database const&,
    AddedRecords const*,
    Executor&);
template void append_sorted_records<RecordCompareAccessedDate>(
    Database const&,
    AddedRecords const*,
    Executor&,
    Ordinal::ContainerType&);
template void resort<RecordCompareAccessedDate>(
    Database const&,
    Ordinal::ContainerType&,
    Executor&);
template std::vector<Record> sorted_records<RecordCompareModifiedDate>(
    Database const&,
    AddedRecords const*,
    Executor&);
template void append_sorted_records<RecordCompareModifiedDate>(
    Database const&,
    AddedRecords const*,
    Executor&,
    Ordinal::ContainerType&);
template void resort<RecordCompareModifiedDate>(
    Database const&,
    Ordinal::ContainerType&,
    Executor&);
template std::vector<Record> sorted_records<RecordComparePath>(
    Database const&,
    AddedRecords const*,
    Executor&);
template void append_sorted_records<RecordComparePath>(
    Database const&,
    AddedRecords const*,
    Executor&,
    Ordinal::ContainerType&);
template void resort<RecordComparePath>(Database const&, Ordinal::ContainerType&, Executor&);

} // namespace detail

template <typename Comparison>
GenericOrdinal<Comparison>::GenericOrdinal(Database const& db)
    : db_(&db) {
}

template <typename Comparison>
void GenericOrdinal<Comparison>::set_database(Database const& db) {
  db_ = &db;
}

template <typename Comparison>
void GenericOrdinal<Comparison>::prepare(detail::Executor& executor) {
  records_.clear();
  records_.clear();
  detail::append_sorted_records<Comparison>(*db_, nullptr, executor, records_);
}

template <typename Comparison>
void GenericOrdinal<Comparison>::resolve(
    detail::AddedRecords const& added,
    detail::Executor& executor) {
  std::vector<Record> records =
      detail::sorted_records<Comparison>(*db_, &added, executor);

  detail::merge_sorted(records_, records, OrderFor<Comparison>{*db_});
}

template <typename Comparison>
void GenericOrdinal<Comparison>::remove(Record rec) {
  records_.erase(find(rec));
}

template <typename Comparison>
void GenericOrdinal<Comparison>::add(Record rec) {
  records_.insert(upper_bound(rec, OrderFor<Comparison>{*db_}), rec);
}

template <typename Comparison>
Ordinal::ContainerType::const_iterator GenericOrdinal<Comparison>::find(Record rec) const {
  return const_cast<GenericOrdinal*>(this)->find(rec);
}

template <typename Comparison>
Ordinal::ContainerType::iterator GenericOrdinal<Comparison>::find(Record rec) {
  BOOST_ASSERT(!records_.empty());
  if constexpr(kBreaksTies<Comparison>) {
    auto exact = lower_bound(rec, OrderFor<Comparison>{*db_});
    // find() relies on the record being at the exact place the order gives it.
    // If it isn't, the ordinal was built or changed without keeping the order
    // of equivalent records, which is a programmer error.
    if(exact == records_.end() || *exact != rec) {
      verify_integrity();
      BOOST_ASSERT_MSG(false, "Record is not at its place in the ordinal");
    }
    return exact;
  }
  else {
    auto ref = lower_bound(rec, Comparison{*db_});
    // If we didn't find an item, check that ordinal is still valid.
    for(; ref != records_.end() && *ref != rec; ++ref) {
    }
    if(ref == records_.end()) {
      verify_integrity();
      BOOST_ASSERT_MSG(false, "Record is not in the ordinal");
    }
    return ref;
  }
}

template <typename Comparison>
void GenericOrdinal<Comparison>::handle_record_changed(
    Ordinal::ContainerType::iterator old_location,
    Record rec) {
  // Erasing and reinserting only moves elements within a segment, where
  // shifting everything between the old and new location could touch the
  // whole ordinal.
  records_.erase(old_location);
  // For orderings that don't break ties lower_bound places the record ahead of
  // any equivalent records, as the shifting implementation did.
  records_.insert(lower_bound(rec, OrderFor<Comparison>{*db_}), rec);
}

template <typename Comparison>
void GenericOrdinal<Comparison>::reorder() {
  detail::InlineExecutor executor;
  detail::resort<Comparison>(*db_, records_, executor);
}

template <typename Comparison>
void GenericOrdinal<Comparison>::remap(Remap const& remap) {
  for(Record& rec : records_) {
    rec = remap(rec);
  }
}

template <typename Comparison>
void GenericOrdinal<Comparison>::untrack() {
  records_.clear();
  records_.shrink_to_fit();
  set_active(false);
}

template <typename Comparison>
void GenericOrdinal<Comparison>::shrink_to_fit() {
  records_.shrink_to_fit();
}

template <typename Comparison>
void GenericOrdinal<Comparison>::verify_integrity() const {
#if FSDB_ENABLE_INTEGRITY_CHECKS
  BOOST_ASSERT(records_.empty() || records_.size() == db_->record_count());
  OrderFor<Comparison> compare{*db_};
  auto sorted_until = std::ranges::is_sorted_until(records_, compare);
  if(sorted_until != records_.end()) {
    for(auto i = records_.begin(); i <= sorted_until; ++i) {
      BOOST_ASSERT_MSG(db_->contains(*i), "Ordinal contains a removed record");
      LOG(ERROR) << *i << " " << i->path(*db_);
    }
    BOOST_ASSERT_MSG(false, "Range is not sorted");
  }
#endif
}

template class GenericOrdinal<RecordCompareName>;
template class GenericOrdinal<RecordCompareSize>;
template class GenericOrdinal<RecordCompareCreatedDate>;
template class GenericOrdinal<RecordCompareAccessedDate>;
template class GenericOrdinal<RecordCompareModifiedDate>;
template class GenericOrdinal<RecordComparePath>;

PathOrdinal::PathOrdinal(Database const& db)
    : GenericOrdinal<RecordComparePath>(db) {
  // The path ordinal is always active because the hierarchical algorithms need it.
  set_active(true);
}

namespace {
// Compares the path to rec with the path given by components, the same way
// the path ordinal orders records: name by name from the top down, with a
// directory before everything below it. scratch is reused between calls to
// avoid allocating.
// Compares the path of rec with components, whose names have the ids in
// ids. A name is only read where its id differs from the component's, since
// each name has one id: equal ids are equal names, which is most of them
// near the end of a search.
std::weak_ordering compare_path(
    Database const& db,
    Record rec,
    Span<StringView const> components,
    Span<detail::NameId const> ids,
    std::vector<detail::NameId>& scratch) {
  scratch.clear();
  scratch.push_back(detail::Access::row(db, rec).name);
  for_each_ancestor(db, rec, [&](Directory dir) {
    scratch.push_back(detail::Access::row(db, dir).name);
  });

  // scratch goes from the record up, so it's compared in reverse.
  char const* const base = detail::Access::names(db).base();
  auto name = scratch.rbegin();
  std::size_t i = 0;
  for(; name != scratch.rend() && i != components.size(); ++name, ++i) {
    if(*name == ids[i]) {
      continue;
    }
    int const result = detail::NamePool::name_at(base, *name).compare(components[i]);
    BOOST_ASSERT(result != 0);
    return result < 0 ? std::weak_ordering::less : std::weak_ordering::greater;
  }
  if(name != scratch.rend()) {
    return std::weak_ordering::greater;
  }
  return i == components.size() ? std::weak_ordering::equivalent
                                : std::weak_ordering::less;
}

// The end of the records below the directory at of, which follow it.
template <typename Container, typename Iterator>
Iterator descendant_end(Database const& db, Container& records, Iterator of) {
  Directory const ancestor = of->as_directory();
  // Must be a directory.
  BOOST_ASSERT(ancestor);

  auto first = std::next(of);
  // If we don't have any children.
  if(first == records.end() || first->parent(db) != ancestor) {
    return first;
  }

  // A directory's descendants are all of the records straight after it, so
  // they end at the first record that isn't one. Most directories have few
  // descendants, so the search gallops out from the first.
  auto below = [&](Record rec) {
    return detail::is_ancestor_of(db, ancestor, rec);
  };
  auto remaining = static_cast<std::size_t>(std::distance(first, records.end()));
  return detail::gallop_partition_point(records, first, remaining, below);
}
} // namespace

Ordinal::ContainerType::const_iterator PathOrdinal::find_path(
    Span<StringView const> components) const {
  if(records_.empty() || components.empty()) {
    return records_.end();
  }

  // A component that isn't any record's name can't be on a record's path.
  detail::NamePool const& names = detail::Access::names(db());
  std::vector<detail::NameId> ids;
  ids.reserve(components.size());
  for(StringView const component : components) {
    detail::NameId const id = names.find(component);
    if(id == detail::NamePool::kNoRoom) {
      return records_.end();
    }
    ids.push_back(id);
  }

  std::vector<detail::NameId> scratch;
  auto found =
      records_.partition_point(records_.begin(), records_.end(), [&](Record rec) {
        return compare_path(db(), rec, components, ids, scratch) < 0;
      });
  if(found != records_.end() &&
     compare_path(db(), *found, components, ids, scratch) == 0) {
    return found;
  }
  return records_.end();
}

Ordinal::SliceType PathOrdinal::get_descendant_range(ContainerType::iterator of) {
  return {std::next(of), descendant_end(db(), records_, of)};
}

Ordinal::ViewType PathOrdinal::get_descendant_range(
    ContainerType::const_iterator of) const {
  return {std::next(of), descendant_end(db(), records_, of)};
}

void PathOrdinal::handle_records_changed(Ordinal::SliceType changed_range, Record rec) {
  if(changed_range.begin() == changed_range.end()) {
    return;
  }

  // Optimised version when there's only one element
  if(std::next(changed_range.begin()) == changed_range.end()) {
    GenericOrdinal<RecordComparePath>::handle_record_changed(
        changed_range.begin(),
        rec);
  }
  else {
    RecordComparePath compare{db()};

    // At this point the range has been mutated so the entire range is no
    // longer sorted -- only half of the array before the changes records,
    // and the half after the old location are still considered sorted.
    auto new_location =
        lower_bound(records_.begin(), changed_range.begin(), rec, compare);

    if(new_location == changed_range.begin()) {
      new_location = lower_bound(changed_range.end(), records_.end(), rec, compare);
    }

    if(changed_range.begin() < new_location) {
      records_.rotate(changed_range.begin(), changed_range.end(), new_location);
    }
    else if(new_location < changed_range.begin()) {
      records_.rotate(new_location, changed_range.begin(), changed_range.end());
    }
  }
}

Ordinals::Ordinals(OrdinalsCreationInfo const& info)
    : db_(&info.db())
    , name_(info.db())
    , size_(info.db())
    , created_(info.db())
    , accessed_(info.db())
    , modified_(info.db())
    , path_(info.db()) {
  name_.set_active(info.track_name_ordinal());
  size_.set_active(info.track_size_ordinal());
  created_.set_active(info.track_created_ordinal());
  accessed_.set_active(info.track_accessed_ordinal());
  modified_.set_active(info.track_modified_ordinal());
}

void Ordinals::set_database(Database const& db) {
  db_ = &db;
  name_.set_database(db);
  path_.set_database(db);
  size_.set_database(db);
  created_.set_database(db);
  accessed_.set_database(db);
  modified_.set_database(db);
}

template <typename Fn>
void Ordinals::for_each_active(Fn&& fn) {
  // There's always a path ordinal because it's needed for the hierarchical
  // algorithms.
  fn(path_);
  if(name_.active()) {
    fn(name_);
  }
  if(size_.active()) {
    fn(size_);
  }
  if(created_.active()) {
    fn(created_);
  }
  if(accessed_.active()) {
    fn(accessed_);
  }
  if(modified_.active()) {
    fn(modified_);
  }
}

void Ordinals::on_added(Record rec) {
  for_each_active([rec](auto& ordinal) { ordinal.add(rec); });
}

void Ordinals::on_bulk_added(detail::AddedRecords const& added, detail::Executor& executor) {
  for_each_active([&](auto& ordinal) { ordinal.resolve(added, executor); });
}

void Ordinals::on_removing(Record rec) {
  for_each_active([rec](auto& ordinal) { ordinal.remove(rec); });
}

template <typename Fn>
void Ordinals::with_reordered(detail::RecordChange change, Fn&& fn) {
  auto const if_active = [&](auto& ordinal) {
    if(ordinal.active()) {
      fn(ordinal);
    }
  };
  switch(change) {
    case detail::RecordChange::Name:
      if_active(name_);
      return;
    case detail::RecordChange::Size:
      if_active(size_);
      return;
    case detail::RecordChange::Created:
      if_active(created_);
      return;
    case detail::RecordChange::Modified:
      if_active(modified_);
      return;
    case detail::RecordChange::Accessed:
      if_active(accessed_);
      return;
    case detail::RecordChange::Parent:
      return;
  }
}

namespace {
bool changes_path(detail::RecordChange change) {
  return change == detail::RecordChange::Name ||
         change == detail::RecordChange::Parent;
}
} // namespace

void Ordinals::on_changing(Record rec, detail::RecordChange change) {
#if FSDB_ENABLE_INTEGRITY_CHECKS
  verify_integrity();
#endif
  if(changes_path(change)) {
    // A record's place in path order also places everything below it, so
    // moving or renaming a directory moves its descendants with it.
    BOOST_ASSERT(!path_.records().empty());
    auto const begin = path_.find(rec);
    if(rec.is_directory()) {
      // Descendants don't include the directory itself, so it's added back in.
      auto descendants = path_.get_descendant_range(begin);
      BOOST_ASSERT(descendants.begin() == std::next(begin));
      pending_path_range_ = {begin, descendants.end()};
    }
    else {
      // Files are always a group of one.
      pending_path_range_ = {begin, std::next(begin)};
    }
  }
  with_reordered(change, [&](auto& ordinal) {
    pending_location_ = ordinal.find(rec);
  });
}

void Ordinals::on_changed(Record rec, detail::RecordChange change) {
  with_reordered(change, [&](auto& ordinal) {
    ordinal.handle_record_changed(pending_location_, rec);
  });
  if(changes_path(change)) {
    BOOST_ASSERT(!path_.records().empty());
    path_.handle_records_changed(pending_path_range_, rec);
  }
#if FSDB_ENABLE_INTEGRITY_CHECKS
  verify_integrity();
#endif
}

void Ordinals::on_values_changed(detail::RecordChange change) {
  with_reordered(change, [](auto& ordinal) { ordinal.reorder(); });
  if(changes_path(change)) {
    path_.reorder();
  }
  verify_integrity();
}

void Ordinals::on_remapped(Remap const& remap) {
  for_each_active([&remap](auto& ordinal) { ordinal.remap(remap); });
}

void Ordinals::on_reset() {
}

void Ordinals::on_ordinal_untracking(RecordAttribute /*which*/) {
}

void Ordinals::on_column_removing(RecordAttribute /*which*/) {
}

void Ordinals::verify_integrity() const {
#if FSDB_ENABLE_INTEGRITY_CHECKS
  name_.verify_integrity();
  path_.verify_integrity();
  size_.verify_integrity();
  created_.verify_integrity();
  accessed_.verify_integrity();
  modified_.verify_integrity();
#endif
}

void Ordinals::untrack_all() {
  untrack_name();
  untrack_size();
  untrack_created();
  untrack_accessed();
  untrack_modified();
}

void Ordinals::untrack_name() {
  name_.untrack();
}

void Ordinals::untrack_size() {
  size_.untrack();
}

void Ordinals::untrack_created() {
  created_.untrack();
}

void Ordinals::untrack_accessed() {
  accessed_.untrack();
}

void Ordinals::untrack_modified() {
  modified_.untrack();
}

void Ordinals::shrink_to_fit() {
  name_.shrink_to_fit();
  path_.shrink_to_fit();
  size_.shrink_to_fit();
  created_.shrink_to_fit();
  accessed_.shrink_to_fit();
  modified_.shrink_to_fit();
}

void Ordinals::track_all(detail::Executor& executor) {
  name_.set_active(true);
  size_.set_active(true);
  created_.set_active(true);
  accessed_.set_active(true);
  modified_.set_active(true);
  name_.prepare(executor);
  path_.prepare(executor);
  size_.prepare(executor);
  created_.prepare(executor);
  accessed_.prepare(executor);
  modified_.prepare(executor);
}
void Ordinals::track_name(detail::Executor& executor) {
  name_.set_active(true);
  name_.prepare(executor);
}
void Ordinals::track_path(detail::Executor& executor) {
  // Path ordinal is always tracked.
  path_.prepare(executor);
}
void Ordinals::track_size(detail::Executor& executor) {
  size_.set_active(true);
  size_.prepare(executor);
}
void Ordinals::track_created(detail::Executor& executor) {
  created_.set_active(true);
  created_.prepare(executor);
}
void Ordinals::track_accessed(detail::Executor& executor) {
  accessed_.set_active(true);
  accessed_.prepare(executor);
}
void Ordinals::track_modified(detail::Executor& executor) {
  modified_.set_active(true);
  modified_.prepare(executor);
}

NameOrdinal const& Ordinals::name() const {
  return name_;
}

PathOrdinal const& Ordinals::path() const {
  return path_;
}

SizeOrdinal const& Ordinals::size() const {
  return size_;
}

CreatedOrdinal const& Ordinals::created() const {
  return created_;
}

AccessedOrdinal const& Ordinals::accessed() const {
  return accessed_;
}

ModifiedOrdinal const& Ordinals::modified() const {
  return modified_;
}

NameOrdinal& Ordinals::name() {
  return name_;
}

PathOrdinal& Ordinals::path() {
  return path_;
}

SizeOrdinal& Ordinals::size() {
  return size_;
}

CreatedOrdinal& Ordinals::created() {
  return created_;
}

AccessedOrdinal& Ordinals::accessed() {
  return accessed_;
}

ModifiedOrdinal& Ordinals::modified() {
  return modified_;
}

} // namespace fsdb
