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
#include <algorithm>
#include <boost/archive/binary_iarchive.hpp>
#include <boost/archive/binary_oarchive.hpp>
#include <boost/test/unit_test.hpp>

#include <array>
#include <ctime>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "Access.hpp"
#include "RecordCompare.hpp"
#include "RecordObserver.hpp"
#include "fsdb/Algorithm.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"

namespace fsdb::detail {
inline std::ostream& operator<<(std::ostream& out, RecordChange change) {
  return out << static_cast<int>(change);
}
} // namespace fsdb::detail

namespace {

using fsdb::Database;
using fsdb::Directory;
using fsdb::File;
using fsdb::Record;
using fsdb::RecordProperties;
using fsdb::detail::Access;
using fsdb::detail::RecordChange;

enum class Kind {
  Added,
  BulkAdded,
  Removing,
  Changing,
  Changed,
  ValuesChanged,
  Remapped,
  Reset,
};

inline std::ostream& operator<<(std::ostream& out, Kind kind) {
  return out << static_cast<int>(kind);
}

struct Event {
  Kind kind;
  Record rec;
  RecordChange change = RecordChange::Name;
  // What the observer could see of rec when it was told.
  bool contained = false;
  std::string name;
  Record parent;
  bool in_path_ordinal = false;
  bool path_ordinal_sorted = false;
  std::size_t path_ordinal_size = 0;
  std::uint64_t size = 0;
  std::time_t created = 0;
  // For ValuesChanged.
  bool size_ordinal_active = false;
  bool size_ordinal_sorted = false;
  // For BulkAdded.
  std::vector<Record> bulk;
  // For Remapped.
  std::optional<fsdb::Remap> remap;
};

// Logs every call, with what could be seen of the record at the time.
class RecordingObserver final : public fsdb::detail::RecordObserver {
 public:
  explicit RecordingObserver(
      Database& db,
      std::vector<std::pair<int, Event>>* shared = nullptr,
      int id = 0)
      : db_(db)
      , shared_(shared)
      , id_(id) {
    Access::add_observer(db_, *this);
  }
  ~RecordingObserver() {
    if(attached_) {
      Access::remove_observer(db_, *this);
    }
  }
  RecordingObserver(RecordingObserver const&) = delete;
  RecordingObserver& operator=(RecordingObserver const&) = delete;

  void detach() {
    Access::remove_observer(db_, *this);
    attached_ = false;
  }

  void on_added(Record rec) override {
    log(snapshot(Kind::Added, rec));
  }
  void on_bulk_added(
      fsdb::detail::AddedRecords const& added,
      fsdb::detail::Executor&) override {
    Event e{.kind = Kind::BulkAdded, .rec = Record()};
    added.for_each(db_, [&](Record rec) { e.bulk.push_back(rec); });
    BOOST_TEST(added.size(db_) == e.bulk.size());
    log(std::move(e));
  }
  void on_removing(Record rec) override {
    log(snapshot(Kind::Removing, rec));
  }
  void on_changing(Record rec, RecordChange change) override {
    Event e = snapshot(Kind::Changing, rec);
    e.change = change;
    log(std::move(e));
  }
  void on_changed(Record rec, RecordChange change) override {
    Event e = snapshot(Kind::Changed, rec);
    e.change = change;
    log(std::move(e));
  }
  void on_values_changed(RecordChange change) override {
    Event e{.kind = Kind::ValuesChanged, .rec = Record()};
    e.change = change;
    // An untracked ordinal is empty, and the tests have records.
    auto const& size = db_.ordinal(fsdb::RecordAttribute::Size);
    e.size_ordinal_active = size.size() != 0;
    e.size_ordinal_sorted = std::ranges::is_sorted(
        size,
        fsdb::RecordCompareSize(db_));
    log(std::move(e));
  }
  void on_remapped(fsdb::Remap const& remap) override {
    Event e{.kind = Kind::Remapped, .rec = Record()};
    e.remap = remap;
    log(std::move(e));
  }
  void on_reset() override {
    log(Event{.kind = Kind::Reset, .rec = Record()});
  }
  void on_ordinal_untracking(fsdb::RecordAttribute) override {
  }
  void on_column_removing(fsdb::RecordAttribute) override {
  }

  std::vector<Event> events;

 private:
  Event snapshot(Kind kind, Record rec) const {
    Event e{.kind = kind, .rec = rec};
    e.contained = db_.contains(rec);
    if(e.contained) {
      e.name = std::string(rec.name(db_));
      e.parent = rec.parent(db_);
      e.size = rec.size(db_);
      e.created = rec.created(db_);
    }
    auto const& path = db_.ordinal(fsdb::RecordAttribute::Path);
    e.in_path_ordinal = std::ranges::find(path, rec) != path.end();
    e.path_ordinal_size = path.size();
    e.path_ordinal_sorted = std::ranges::is_sorted(
        path,
        fsdb::RecordComparePath(db_));
    return e;
  }

  void log(Event e) {
    if(shared_) {
      shared_->emplace_back(id_, e);
    }
    events.push_back(std::move(e));
  }

  Database& db_;
  std::vector<std::pair<int, Event>>* shared_;
  int id_;
  bool attached_ = true;
};

fsdb::DatabaseCreationInfo all_columns() {
  fsdb::DatabaseCreationInfo info;
  info.track_name_ordinal(true)
      .track_size_ordinal(true)
      .track_created_ordinal(true)
      .track_accessed_ordinal(true)
      .track_modified_ordinal(true);
  return info;
}

RecordProperties props(std::string const& name) {
  return RecordProperties(name).size(1).created(2).accessed(3).modified(4);
}

Kind kind_of(std::vector<Event> const& events, std::size_t i) {
  return events.at(i).kind;
}

} // namespace

BOOST_AUTO_TEST_SUITE(RecordObserver)

BOOST_AUTO_TEST_CASE(add_file_and_directory) {
  Database db(all_columns());
  RecordingObserver obs(db);

  Directory d = db.add_directory(db.root(), props("d"));
  File f = db.add_file(d, props("f"));

  BOOST_REQUIRE_EQUAL(obs.events.size(), 2u);
  BOOST_TEST(obs.events[0].kind == Kind::Added);
  BOOST_TEST(obs.events[0].rec == Record(d));
  BOOST_TEST(obs.events[0].contained);
  BOOST_TEST(obs.events[0].name == "d");
  BOOST_TEST(obs.events[1].kind == Kind::Added);
  BOOST_TEST(obs.events[1].rec == Record(f));
  BOOST_TEST(obs.events[1].name == "f");
  BOOST_TEST(obs.events[1].parent == d);
}

BOOST_AUTO_TEST_CASE(ordinals_updated_before_on_added) {
  Database db(all_columns());
  RecordingObserver const obs(db);

  Directory d = db.add_directory(db.root(), props("m"));
  db.add_file(d, props("z"));
  db.add_file(db.root(), props("a"));
  db.add_file(d, props("b"));

  BOOST_REQUIRE_EQUAL(obs.events.size(), 4u);
  std::size_t expected_size = 1;
  for(Event const& e : obs.events) {
    BOOST_TEST(e.in_path_ordinal);
    BOOST_TEST(e.path_ordinal_size == expected_size);
    BOOST_TEST(e.path_ordinal_sorted);
    ++expected_size;
  }
}

BOOST_AUTO_TEST_CASE(remove_file_and_empty_directory) {
  Database db(all_columns());
  Directory d = db.add_directory(db.root(), props("d"));
  File f = db.add_file(d, props("f"));
  RecordingObserver obs(db);

  db.remove(f);
  db.remove(d);

  BOOST_REQUIRE_EQUAL(obs.events.size(), 2u);
  BOOST_TEST(obs.events[0].kind == Kind::Removing);
  BOOST_TEST(obs.events[0].rec == Record(f));
  BOOST_TEST(obs.events[0].contained);
  BOOST_TEST(obs.events[0].name == "f");
  BOOST_TEST(obs.events[0].parent == d);
  BOOST_TEST(obs.events[1].kind == Kind::Removing);
  BOOST_TEST(obs.events[1].rec == Record(d));
  BOOST_TEST(obs.events[1].contained);
  BOOST_TEST(obs.events[1].name == "d");
  BOOST_TEST(!db.contains(f));
  BOOST_TEST(!db.contains(d));
}

BOOST_AUTO_TEST_CASE(remove_tree_removes_descendants_first) {
  Database db(all_columns());
  Directory top = db.add_directory(db.root(), props("top"));
  Directory sub = db.add_directory(top, props("sub"));
  File f1 = db.add_file(top, props("f1"));
  File f2 = db.add_file(sub, props("f2"));
  Directory empty = db.add_directory(sub, props("empty"));
  File other = db.add_file(db.root(), props("other"));
  RecordingObserver const obs(db);

  db.remove_tree(top);

  BOOST_REQUIRE_EQUAL(obs.events.size(), 5u);
  std::vector<Record> removed;
  for(Event const& e : obs.events) {
    BOOST_TEST(e.kind == Kind::Removing);
    BOOST_TEST(e.contained);
    removed.push_back(e.rec);
  }
  BOOST_TEST(removed.back() == Record(top));
  auto const pos = [&](Record r) {
    return std::ranges::find(removed, r) - removed.begin();
  };
  for(Record r : {Record(sub), Record(f1), Record(f2), Record(empty)}) {
    BOOST_TEST(pos(r) < pos(Record(top)));
  }
  BOOST_TEST(pos(Record(f2)) < pos(Record(sub)));
  BOOST_TEST(pos(Record(empty)) < pos(Record(sub)));
  BOOST_TEST(db.contains(other));
}

BOOST_AUTO_TEST_CASE(rename) {
  Database db(all_columns());
  File f = db.add_file(db.root(), props("b"));
  Directory d = db.add_directory(db.root(), props("d"));
  db.add_file(db.root(), props("c"));
  RecordingObserver obs(db);

  BOOST_TEST(db.rename(f, "z"));
  BOOST_TEST(db.rename(d, "a"));

  BOOST_REQUIRE_EQUAL(obs.events.size(), 4u);
  BOOST_TEST(obs.events[0].kind == Kind::Changing);
  BOOST_TEST(obs.events[0].change == RecordChange::Name);
  BOOST_TEST(obs.events[0].rec == Record(f));
  BOOST_TEST(obs.events[0].name == "b");
  BOOST_TEST(obs.events[1].kind == Kind::Changed);
  BOOST_TEST(obs.events[1].change == RecordChange::Name);
  BOOST_TEST(obs.events[1].rec == Record(f));
  BOOST_TEST(obs.events[1].name == "z");
  BOOST_TEST(obs.events[1].path_ordinal_sorted);
  BOOST_TEST(obs.events[2].kind == Kind::Changing);
  BOOST_TEST(obs.events[2].rec == Record(d));
  BOOST_TEST(obs.events[2].name == "d");
  BOOST_TEST(obs.events[3].kind == Kind::Changed);
  BOOST_TEST(obs.events[3].name == "a");
  BOOST_TEST(obs.events[3].path_ordinal_sorted);
}

BOOST_AUTO_TEST_CASE(rename_directory_with_children_keeps_path_ordinal_sorted) {
  Database db(all_columns());
  Directory d = db.add_directory(db.root(), props("b"));
  db.add_file(d, props("x"));
  db.add_file(d, props("y"));
  db.add_directory(db.root(), props("c"));
  RecordingObserver obs(db);

  db.rename(d, "d");

  BOOST_REQUIRE_EQUAL(obs.events.size(), 2u);
  BOOST_TEST(obs.events[1].kind == Kind::Changed);
  BOOST_TEST(obs.events[1].path_ordinal_sorted);
  BOOST_TEST(obs.events[1].path_ordinal_size == db.record_count());
}

BOOST_AUTO_TEST_CASE(move) {
  Database db(all_columns());
  Directory a = db.add_directory(db.root(), props("a"));
  Directory b = db.add_directory(db.root(), props("b"));
  File f = db.add_file(a, props("f"));
  Directory sub = db.add_directory(a, props("sub"));
  RecordingObserver obs(db);

  db.move(f, b);
  db.move(sub, b);

  BOOST_REQUIRE_EQUAL(obs.events.size(), 4u);
  BOOST_TEST(obs.events[0].kind == Kind::Changing);
  BOOST_TEST(obs.events[0].change == RecordChange::Parent);
  BOOST_TEST(obs.events[0].rec == Record(f));
  BOOST_TEST(obs.events[0].parent == a);
  BOOST_TEST(obs.events[1].kind == Kind::Changed);
  BOOST_TEST(obs.events[1].change == RecordChange::Parent);
  BOOST_TEST(obs.events[1].parent == b);
  BOOST_TEST(obs.events[1].path_ordinal_sorted);
  BOOST_TEST(obs.events[2].kind == Kind::Changing);
  BOOST_TEST(obs.events[2].change == RecordChange::Parent);
  BOOST_TEST(obs.events[2].rec == Record(sub));
  BOOST_TEST(obs.events[2].parent == a);
  BOOST_TEST(obs.events[3].kind == Kind::Changed);
  BOOST_TEST(obs.events[3].parent == b);
  BOOST_TEST(obs.events[3].path_ordinal_sorted);
}

BOOST_AUTO_TEST_CASE(set_attributes_on_file) {
  Database db(all_columns());
  File f = db.add_file(db.root(), props("f"));
  RecordingObserver obs(db);

  db.set_size(f, 10);
  db.set_created(f, 20);
  db.set_modified(f, 30);
  db.set_accessed(f, 40);

  BOOST_REQUIRE_EQUAL(obs.events.size(), 8u);
  std::array const expected = {
      RecordChange::Size,
      RecordChange::Created,
      RecordChange::Modified,
      RecordChange::Accessed};
  for(std::size_t i = 0; i != 4; ++i) {
    BOOST_TEST_INFO("change " << i);
    BOOST_TEST(obs.events[2 * i].kind == Kind::Changing);
    BOOST_TEST(obs.events[2 * i].change == expected[i]);
    BOOST_TEST(obs.events[2 * i].rec == Record(f));
    BOOST_TEST(obs.events[2 * i + 1].kind == Kind::Changed);
    BOOST_TEST(obs.events[2 * i + 1].change == expected[i]);
    BOOST_TEST(obs.events[2 * i + 1].rec == Record(f));
  }
  // Old and new values are visible respectively.
  BOOST_TEST(obs.events[0].size == 1u);
  BOOST_TEST(obs.events[1].size == 10u);
  BOOST_TEST(obs.events[2].created == 2);
  BOOST_TEST(obs.events[3].created == 20);
}

BOOST_AUTO_TEST_CASE(set_attributes_on_directory) {
  Database db(all_columns());
  Directory d = db.add_directory(db.root(), props("d"));
  RecordingObserver obs(db);

  db.set_size(d, 10);
  db.set_created(d, 20);
  db.set_modified(d, 30);
  db.set_accessed(d, 40);

  BOOST_REQUIRE_EQUAL(obs.events.size(), 8u);
  std::array const expected = {
      RecordChange::Size,
      RecordChange::Created,
      RecordChange::Modified,
      RecordChange::Accessed};
  for(std::size_t i = 0; i != 4; ++i) {
    BOOST_TEST_INFO("change " << i);
    BOOST_TEST(obs.events[2 * i].kind == Kind::Changing);
    BOOST_TEST(obs.events[2 * i].change == expected[i]);
    BOOST_TEST(obs.events[2 * i].rec == Record(d));
    BOOST_TEST(obs.events[2 * i + 1].kind == Kind::Changed);
    BOOST_TEST(obs.events[2 * i + 1].change == expected[i]);
  }
  BOOST_TEST(obs.events[0].size == 1u);
  BOOST_TEST(obs.events[1].size == 10u);
}

BOOST_AUTO_TEST_CASE(compact_after_removals) {
  Database db(all_columns());
  Directory d = db.add_directory(db.root(), props("d"));
  File a = db.add_file(d, props("a"));
  File b = db.add_file(d, props("b"));
  File c = db.add_file(d, props("c"));
  db.remove(a);
  RecordingObserver obs(db);

  fsdb::Remap const returned = db.compact();

  BOOST_REQUIRE_EQUAL(obs.events.size(), 1u);
  BOOST_TEST(obs.events[0].kind == Kind::Remapped);
  BOOST_REQUIRE(obs.events[0].remap.has_value());
  fsdb::Remap const& remap = *obs.events[0].remap;
  // The ids shifted down to fill the removed file's slot.
  BOOST_TEST(returned(b) != b);
  BOOST_TEST(remap(b) == returned(b));
  BOOST_TEST(remap(c) == returned(c));
  BOOST_TEST(remap(Record(b)).name(db) == "b");
  BOOST_TEST(remap(c).name(db) == "c");
  BOOST_TEST(remap(d) == d);
  BOOST_TEST(remap(c).parent(db) == d);
}

BOOST_AUTO_TEST_CASE(bulk_add_notifies_once_and_not_per_record) {
  Database db(all_columns());
  Directory d = db.add_directory(db.root(), props("d"));
  File removed = db.add_file(d, props("gone"));
  db.remove(removed);
  RecordingObserver obs(db);

  std::vector<Record> added;
  {
    auto adder = db.begin_bulk_add();
    added.emplace_back(adder.add_file_unordered(d, props("c")));
    added.emplace_back(adder.add_file_unordered(d, props("a")));
    added.emplace_back(adder.add_directory_unordered(d, props("e")));
    added.emplace_back(adder.add_file_unordered(d, props("b")));
    BOOST_TEST(obs.events.empty());
    // The destructor resolves.
  }

  BOOST_REQUIRE_EQUAL(obs.events.size(), 1u);
  BOOST_TEST(obs.events[0].kind == Kind::BulkAdded);
  std::vector<Record> seen = obs.events[0].bulk;
  std::ranges::sort(seen);
  std::ranges::sort(added);
  BOOST_TEST(seen == added, boost::test_tools::per_element());
}

BOOST_AUTO_TEST_CASE(bulk_add_explicit_resolve_then_no_further_notification) {
  Database db(all_columns());
  RecordingObserver obs(db);
  {
    auto adder = db.begin_bulk_add();
    adder.add_file_unordered(db.root(), props("a"));
    adder.add_file_unordered(db.root(), props("b"));
    adder.resolve();
    BOOST_REQUIRE_EQUAL(obs.events.size(), 1u);
    BOOST_TEST(obs.events[0].bulk.size() == 2u);
  }
  // Nothing was added since the resolve.
  BOOST_TEST(obs.events.size() == 1u);
}

BOOST_AUTO_TEST_CASE(bulk_add_nothing_does_not_notify) {
  Database db(all_columns());
  RecordingObserver obs(db);
  {
    auto adder = db.begin_bulk_add();
  }
  BOOST_TEST(obs.events.empty());
}

BOOST_AUTO_TEST_CASE(move_assignment_resets_target_and_source_observers) {
  Database source(all_columns());
  source.add_file(source.root(), props("f"));
  Database target(all_columns());
  RecordingObserver source_obs(source);
  RecordingObserver target_obs(target);

  target = std::move(source);

  BOOST_REQUIRE_EQUAL(target_obs.events.size(), 1u);
  BOOST_TEST(target_obs.events[0].kind == Kind::Reset);
  BOOST_REQUIRE_EQUAL(source_obs.events.size(), 1u);
  BOOST_TEST(source_obs.events[0].kind == Kind::Reset);
  BOOST_TEST(target.record_count() == 1u);
}

BOOST_AUTO_TEST_CASE(move_construction_resets_source_observer) {
  Database source(all_columns());
  source.add_file(source.root(), props("f"));
  RecordingObserver source_obs(source);

  Database target(std::move(source));

  BOOST_REQUIRE_EQUAL(source_obs.events.size(), 1u);
  BOOST_TEST(source_obs.events[0].kind == Kind::Reset);
  BOOST_TEST(target.record_count() == 1u);
}

BOOST_AUTO_TEST_CASE(serialisation_load_resets) {
  Database source(all_columns());
  Directory d = source.add_directory(source.root(), props("d"));
  source.add_file(d, props("f"));

  std::stringstream stream;
  {
    boost::archive::binary_oarchive oar(stream);
    oar << source;
  }

  Database loaded;
  RecordingObserver obs(loaded);
  {
    boost::archive::binary_iarchive iar(stream);
    iar >> loaded;
  }

  BOOST_REQUIRE_EQUAL(obs.events.size(), 1u);
  BOOST_TEST(obs.events[0].kind == Kind::Reset);
  BOOST_TEST(loaded.record_count() == source.record_count());
}

BOOST_AUTO_TEST_CASE(saving_does_not_notify) {
  Database db(all_columns());
  db.add_file(db.root(), props("f"));
  RecordingObserver const obs(db);

  std::stringstream stream;
  boost::archive::binary_oarchive oar(stream);
  oar << db;

  BOOST_TEST(obs.events.empty());
}

BOOST_AUTO_TEST_CASE(observers_notified_in_registration_order) {
  Database db(all_columns());
  std::vector<std::pair<int, Event>> shared;
  RecordingObserver const first(db, &shared, 1);
  RecordingObserver const second(db, &shared, 2);

  File f = db.add_file(db.root(), props("f"));
  db.rename(f, "g");
  db.remove(f);

  BOOST_REQUIRE_EQUAL(shared.size(), 8u);
  for(std::size_t i = 0; i != shared.size(); i += 2) {
    BOOST_TEST_INFO("pair " << i / 2);
    BOOST_TEST(shared[i].first == 1);
    BOOST_TEST(shared[i + 1].first == 2);
    BOOST_TEST(shared[i].second.kind == shared[i + 1].second.kind);
    BOOST_TEST(shared[i].second.rec == shared[i + 1].second.rec);
  }
  BOOST_TEST(first.events.size() == 4u);
  BOOST_TEST(second.events.size() == 4u);
  BOOST_TEST(kind_of(first.events, 0) == Kind::Added);
  BOOST_TEST(kind_of(first.events, 1) == Kind::Changing);
  BOOST_TEST(kind_of(first.events, 2) == Kind::Changed);
  BOOST_TEST(kind_of(first.events, 3) == Kind::Removing);
}

BOOST_AUTO_TEST_CASE(removed_observer_gets_nothing_more) {
  Database db(all_columns());
  RecordingObserver const kept(db);
  RecordingObserver dropped(db);

  db.add_file(db.root(), props("a"));
  dropped.detach();
  File b = db.add_file(db.root(), props("b"));
  db.rename(b, "c");

  BOOST_TEST(dropped.events.size() == 1u);
  BOOST_TEST(kept.events.size() == 4u);
}

BOOST_AUTO_TEST_CASE(compute_directory_sizes_notifies_values_changed) {
  Database db(all_columns());
  Directory d = db.add_directory(db.root(), props("d"));
  db.add_file(d, props("f1"));
  db.add_file(d, props("f2"));
  RecordingObserver obs(db);

  fsdb::compute_directory_sizes(db);

  BOOST_REQUIRE_EQUAL(obs.events.size(), 1u);
  BOOST_TEST(obs.events[0].kind == Kind::ValuesChanged);
  BOOST_TEST(obs.events[0].change == RecordChange::Size);
  BOOST_TEST(obs.events[0].size_ordinal_active);
  BOOST_TEST(obs.events[0].size_ordinal_sorted);
}

BOOST_AUTO_TEST_CASE(compute_directory_sizes_without_size_ordinal) {
  fsdb::DatabaseCreationInfo info;
  info.include_file_size(true).include_directory_size(true);
  Database db(info);
  Directory d = db.add_directory(db.root(), props("d"));
  db.add_file(d, props("f"));
  RecordingObserver obs(db);

  fsdb::compute_directory_sizes(db);

  BOOST_REQUIRE_EQUAL(obs.events.size(), 1u);
  BOOST_TEST(obs.events[0].kind == Kind::ValuesChanged);
  BOOST_TEST(!obs.events[0].size_ordinal_active);
}

BOOST_AUTO_TEST_CASE(commit_order_values_changed_then_bulk_added) {
  Database db(all_columns());
  Directory d = db.add_directory(db.root(), props("d"));
  db.add_file(d, props("old"));
  RecordingObserver obs(db);

  std::vector<Record> added;
  {
    auto adder = db.begin_bulk_add();
    added.emplace_back(adder.add_file_unordered(d, props("big").size(1000)));
    added.emplace_back(adder.add_directory_unordered(d, props("sub").size(0)));
    added.emplace_back(adder.add_file_unordered(d, props("small").size(0)));
    fsdb::compute_directory_sizes(db);
    adder.resolve();
  }

  BOOST_REQUIRE_EQUAL(obs.events.size(), 2u);
  BOOST_TEST(obs.events[0].kind == Kind::ValuesChanged);
  BOOST_TEST(obs.events[0].change == RecordChange::Size);
  BOOST_TEST(obs.events[1].kind == Kind::BulkAdded);
  BOOST_TEST(obs.events[1].bulk.size() == added.size());

  auto const& ordinal = db.ordinal(fsdb::RecordAttribute::Size);
  std::vector<Record> in_ordinal(ordinal.begin(), ordinal.end());
  BOOST_TEST(in_ordinal.size() == db.record_count());
  BOOST_TEST(std::ranges::is_sorted(ordinal, fsdb::RecordCompareSize(db)));
  std::ranges::sort(in_ordinal);
  BOOST_TEST((std::ranges::adjacent_find(in_ordinal) == in_ordinal.end()));
}

BOOST_AUTO_TEST_SUITE_END()
