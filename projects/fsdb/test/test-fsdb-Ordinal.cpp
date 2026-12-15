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
#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <vector>
#include "DatabaseGenerator.hpp"
#include "OrdinalChecks.hpp"
#include "RecordCompare.hpp"
#include "fsdb/Algorithm.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Ordinal.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/View.hpp"

namespace {
void check_all_ordinals_sorted(fsdb::Database const& db) {
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(fsdb::RecordAttribute::Name),
          fsdb::RecordCompareName(db)));
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(fsdb::RecordAttribute::Size), //
          fsdb::RecordCompareSize(db)));
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(fsdb::RecordAttribute::CreatedDate), //
          fsdb::RecordCompareCreatedDate(db)));
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(fsdb::RecordAttribute::AccessedDate), //
          fsdb::RecordCompareAccessedDate(db)));
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(fsdb::RecordAttribute::ModifiedDate), //
          fsdb::RecordCompareModifiedDate(db)));
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(fsdb::RecordAttribute::Path),
          fsdb::RecordComparePath(db)));
  ordinal_checks::check_tie_order(db);
}
void check_all_sizes_sorted(fsdb::Database const& db) {
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(fsdb::RecordAttribute::Size),
          fsdb::RecordCompareSize(db)));
  ordinal_checks::check_tie_order(db);
}
} // namespace

BOOST_AUTO_TEST_SUITE(Ordinal)

BOOST_AUTO_TEST_CASE(GenericOrdinal_sorting) {
  DatabaseGenerator dgen;
  fsdb::Database db = dgen.build_recursive_with_ordinals(3, 2);

  check_all_ordinals_sorted(db);
}

BOOST_AUTO_TEST_CASE(PathOrdinal_get_descendants) {
  DatabaseGenerator dgen;
  fsdb::Database const db = dgen.build_recursive_with_ordinals(2, 2);

  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(fsdb::RecordAttribute::Path),
          fsdb::RecordComparePath(db)));

  // Find the root directory
  fsdb::Directory root_dir;
  for(fsdb::Directory dir : db.directories()) {
    if(dir.name(db) == "root") {
      root_dir = dir;
      break;
    }
  }
  BOOST_REQUIRE(root_dir);

  auto const descendants = fsdb::descendants(db, root_dir);
  // depth 0: root (1)
  // depth 1: a, b (2 dirs)
  // depth 2: fa, fb under a; fa, fb under b (4 files)
  // total records = 1+2+4=7.
  // Descendants of root is 6.
  BOOST_CHECK_EQUAL(std::distance(descendants.begin(), descendants.end()), 14);
}

BOOST_AUTO_TEST_CASE(RecordOrderChangeHandler_on_update) {
  DatabaseGenerator dgen;
  fsdb::Database db = dgen.build_recursive_with_ordinals(3, 2);

  // find a file to modify
  fsdb::File file_id;
  for(fsdb::File const file : db.files()) {
    if(file.name(db).ends_with("fa")) {
      // there are multiple files named "fa", just grab one
      file_id = file;
      break;
    }
  }
  BOOST_REQUIRE(file_id);

  std::uint64_t old_size = file_id.size(db);
  db.set_size(file_id, old_size + 100000);

  // verify it is still sorted
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(fsdb::RecordAttribute::Size),
          fsdb::RecordCompareSize(db)));

  // and the size was updated
  BOOST_CHECK_EQUAL(file_id.size(db), old_size + 100000);
}

BOOST_AUTO_TEST_CASE(PathOrdinal_get_descendants_no_children) {
  DatabaseGenerator dgen;
  fsdb::Database const db = dgen.build_recursive_with_ordinals(0, 0);

  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(fsdb::RecordAttribute::Path),
          fsdb::RecordComparePath(db)));

  // Find the root directory
  fsdb::Directory root_dir;
  for(fsdb::Directory dir : db.directories()) {
    if(dir.name(db) == "root") {
      root_dir = dir;
      break;
    }
  }
  BOOST_REQUIRE(root_dir);

  auto descendants = fsdb::descendants(db, root_dir);
  BOOST_CHECK(descendants.empty());
}

BOOST_AUTO_TEST_CASE(Ordinal_add_file) {
  DatabaseGenerator dgen;
  fsdb::Database db = dgen.build_recursive_with_ordinals(3, 2);
  check_all_ordinals_sorted(db);

  auto const root_id = db.root();
  fsdb::RecordProperties props("new_file");
  props.size(1234).created(10).accessed(20).modified(30);
  auto const new_file_id = db.add_file(root_id, props);
  BOOST_REQUIRE(new_file_id);

  check_all_ordinals_sorted(db);

  // Check if we can find the new file in an ordinal
  auto it = db.ordinal(fsdb::RecordAttribute::Name).find(new_file_id);
  BOOST_REQUIRE(it != db.ordinal(fsdb::RecordAttribute::Name).end());
  BOOST_CHECK(it->name(db) == "new_file");
}

BOOST_AUTO_TEST_CASE(Ordinal_add_directory) {
  DatabaseGenerator dgen;
  fsdb::Database db = dgen.build_recursive_with_ordinals(3, 2);
  check_all_ordinals_sorted(db);

  auto const root_id = db.root();
  fsdb::RecordProperties props("new_dir");
  props.size(1234).created(10).accessed(20).modified(30);

  auto const new_dir_id = db.add_directory(root_id, props);
  BOOST_REQUIRE(new_dir_id);

  check_all_ordinals_sorted(db);

  // Check if we can find the new file in an ordinal
  auto it = db.ordinal(fsdb::RecordAttribute::Name).find(new_dir_id);
  BOOST_REQUIRE(it != db.ordinal(fsdb::RecordAttribute::Name).end());
  BOOST_CHECK(it->name(db) == "new_dir");
}

BOOST_AUTO_TEST_CASE(Ordinal_remove_file) {
  DatabaseGenerator dgen;
  fsdb::Database db = dgen.build_recursive_with_ordinals(3, 2);
  check_all_ordinals_sorted(db);

  size_t const initial_size = db.ordinal(fsdb::RecordAttribute::Name).size();

  // find a file to remove
  fsdb::File const file_id = *db.files().begin();
  db.remove(file_id);

  check_all_ordinals_sorted(db);

  BOOST_CHECK_EQUAL(db.ordinal(fsdb::RecordAttribute::Name).size(), initial_size - 1);
}

BOOST_AUTO_TEST_CASE(Ordinal_remove_directory) {
  DatabaseGenerator dgen;
  fsdb::Database db = dgen.build_recursive_with_ordinals(2, 2);
  check_all_ordinals_sorted(db);

  // Add an empty directory to remove, as generator creates files everywhere.
  auto const root_id = db.root();
  fsdb::RecordProperties props("removable_dir");
  props.size(1234).created(10).accessed(20).modified(30);
  auto const new_dir_id = db.add_directory(root_id, props);
  BOOST_REQUIRE(new_dir_id);

  check_all_ordinals_sorted(db);
  size_t const initial_size = db.ordinal(fsdb::RecordAttribute::Name).size();

  db.remove(new_dir_id);

  check_all_ordinals_sorted(db);

  BOOST_CHECK_EQUAL(db.ordinal(fsdb::RecordAttribute::Name).size(), initial_size - 1);
}

BOOST_AUTO_TEST_CASE(Ordinal_rename_file) {
  DatabaseGenerator dgen;
  fsdb::Database db = dgen.build_recursive_with_ordinals(3, 2);
  check_all_ordinals_sorted(db);

  // find a file to rename
  fsdb::File const file_id = *db.files().begin();
  db.rename(file_id, "renamed_file");

  check_all_ordinals_sorted(db);

  BOOST_CHECK_EQUAL(file_id.name(db), "renamed_file");
}

BOOST_AUTO_TEST_CASE(Ordinal_update_file_dates) {
  DatabaseGenerator dgen;
  fsdb::Database db = dgen.build_recursive_with_ordinals(3, 2);

  check_all_ordinals_sorted(db);

  // find a file to update
  fsdb::File const file_id = *db.files().begin();

  db.set_created(file_id, 42);
  db.set_accessed(file_id, 43);
  db.set_modified(file_id, 44);

  check_all_ordinals_sorted(db);

  BOOST_CHECK_EQUAL(file_id.created(db), 42);
  BOOST_CHECK_EQUAL(file_id.accessed(db), 43);
  BOOST_CHECK_EQUAL(file_id.modified(db), 44);
}

// The name of the nth file in each directory made by the functions below.
// Siblings never share a name, as in a real file system, so names only tie
// between records in different directories.
std::string tied_file_name(int n) {
  return "same" + std::to_string(n);
}

// Records with the same properties, so that every ordering has a lot of
// equivalent records. Each directory is inside the previous one, so they can
// all be called "same", and they all have files with the same names.
fsdb::Database build_with_many_ties(int directories, int files_per_directory) {
  fsdb::DatabaseCreationInfo info;
  info.track_name_ordinal(true)
      .track_size_ordinal(true)
      .track_created_ordinal(true)
      .track_accessed_ordinal(true)
      .track_modified_ordinal(true);
  fsdb::Database db(info);
  fsdb::RecordProperties same("same");
  same.size(7).created(10).accessed(20).modified(30);
  auto parent = db.root();
  for(int d = 0; d < directories; ++d) {
    parent = db.add_directory(parent, same);
    for(int f = 0; f < files_per_directory; ++f) {
      auto const name = tied_file_name(f);
      fsdb::RecordProperties file(name);
      file.size(7).created(10).accessed(20).modified(30);
      db.add_file(parent, file);
    }
  }
  return db;
}

BOOST_AUTO_TEST_CASE(Ordinal_equivalent_records_stay_ordered_when_added) {
  // Enough to grow the tables several times.
  auto db = build_with_many_ties(40, 40);
  check_all_ordinals_sorted(db);
  BOOST_CHECK_EQUAL(
      db.ordinal(fsdb::RecordAttribute::Name).size(),
      db.record_count());
}

BOOST_AUTO_TEST_CASE(Ordinal_equivalent_records_stay_ordered_when_removed) {
  auto db = build_with_many_ties(10, 10);
  check_all_ordinals_sorted(db);

  // Remove from the front, leaving free slots that later records are added
  // to, among records they're equivalent to.
  while(db.file_count() > 5) {
    db.remove(*db.files().begin());
    check_all_ordinals_sorted(db);
  }

  // Directories can only be removed once they're empty. Add some to remove,
  // one in each of the existing directories so that they can share a name.
  std::vector<fsdb::Directory> parents(
      db.directories().begin(),
      db.directories().end());
  fsdb::RecordProperties extra("extra");
  extra.size(7).created(10).accessed(20).modified(30);
  std::vector<fsdb::Directory> extras;
  extras.reserve(parents.size());
  for(auto parent : parents) {
    extras.push_back(db.add_directory(parent, extra));
  }
  check_all_ordinals_sorted(db);
  for(auto dir : extras) {
    db.remove(dir);
    check_all_ordinals_sorted(db);
  }

  // Added records reuse the free slots.
  auto const end = db.file_count();
  for(int f = 0; f < 20; ++f) {
    // RecordProperties refers to the name, so it has to outlive it.
    std::string const name = "reused" + std::to_string(f);
    fsdb::RecordProperties file(name);
    file.size(7).created(10).accessed(20).modified(30);
    db.add_file(parents.back(), file);
    check_all_ordinals_sorted(db);
  }
  BOOST_CHECK_EQUAL(db.file_count(), end + 20);
}

BOOST_AUTO_TEST_CASE(Ordinal_equivalent_records_stay_ordered_when_changed) {
  auto db = build_with_many_ties(10, 10);
  check_all_ordinals_sorted(db);

  // Move records away from, back to and between their equivalent records.
  auto const count = db.file_count();
  std::vector<fsdb::File> files(db.files().begin(), db.files().end());
  for(std::size_t i = 0; i < count; i += 3) {
    auto const id = files[i];
    db.set_size(id, (i % 2) ? 7 : 1000 + i);
    db.set_created(id, (i % 3) ? 10 : 5);
    db.set_accessed(id, 20);
    db.set_modified(id, 31);
    check_all_ordinals_sorted(db);
  }
  for(std::size_t i = 0; i < count; i += 3) {
    auto id = files[i];
    db.set_size(id, 7);
    db.set_created(id, 10);
    db.set_modified(id, 30);
    check_all_ordinals_sorted(db);
  }
}

// Adds records in bulk, so that the ordinals sort them in one go in resolve
// rather than inserting each one. The properties cycle through a few values,
// so there are many equivalent records, among both files and directories. As
// in build_with_many_ties, each directory is inside the previous one, carrying
// on from the last directory added by an earlier call.
void bulk_add_with_many_ties(fsdb::Database& db, int directories, int files_per_directory) {
  int i = 0;
  auto const props = [&i](std::string const& name) {
    ++i;
    fsdb::RecordProperties p(name);
    p.size(i % 3).created(10 + i % 2).accessed(20 + i % 4).modified(30 + i % 3);
    return p;
  };
  // The directory added last is the deepest.
  auto parent = db.root();
  for(fsdb::Directory dir : db.directories()) {
    parent = dir;
  }
  auto adder = db.begin_bulk_add();
  for(int d = 0; d < directories; ++d) {
    parent = adder.add_directory_unordered(parent, props("same"));
    for(int f = 0; f < files_per_directory; ++f) {
      adder.add_file_unordered(parent, props(tied_file_name(f)));
    }
  }
}

BOOST_AUTO_TEST_CASE(Ordinal_equivalent_records_stay_ordered_when_bulk_added) {
  fsdb::DatabaseCreationInfo info;
  info.track_name_ordinal(true)
      .track_size_ordinal(true)
      .track_created_ordinal(true)
      .track_accessed_ordinal(true)
      .track_modified_ordinal(true);
  fsdb::Database db(info);

  // Into empty ordinals.
  bulk_add_with_many_ties(db, 40, 40);
  check_all_ordinals_sorted(db);

  // Few enough to be inserted one at a time.
  bulk_add_with_many_ties(db, 2, 2);
  check_all_ordinals_sorted(db);

  // Enough to rebuild the ordinals around them.
  bulk_add_with_many_ties(db, 20, 20);
  check_all_ordinals_sorted(db);

  db.generate_all_ordinals();
  check_all_ordinals_sorted(db);
  BOOST_CHECK_EQUAL(
      db.ordinal(fsdb::RecordAttribute::Size).size(),
      db.record_count());
}

BOOST_AUTO_TEST_CASE(
    Ordinal_size_stays_ordered_when_directory_sizes_computed_before_resolve) {
  fsdb::DatabaseCreationInfo info;
  info.track_size_ordinal(true);
  fsdb::Database db(info);

  // Existing directories and files, already in the size ordinal.
  fsdb::Directory const root = db.add_directory(
      db.root(),
      fsdb::RecordProperties("root").size(0));
  fsdb::Directory const a = db.add_directory(
      root,
      fsdb::RecordProperties("a").size(0));
  fsdb::Directory const b = db.add_directory(
      root,
      fsdb::RecordProperties("b").size(0));
  db.add_file(a, fsdb::RecordProperties("a1").size(10));
  db.add_file(b, fsdb::RecordProperties("b1").size(20));
  db.add_file(b, fsdb::RecordProperties("b2").size(30));
  fsdb::compute_directory_sizes(db);
  check_all_sizes_sorted(db);

  // What RecordCollector::commit does: compute the sizes, then resolve.
  {
    auto adder = db.begin_bulk_add();
    adder.add_file_unordered(a, fsdb::RecordProperties("big").size(1000000));
    adder.add_file_unordered(a, fsdb::RecordProperties("big2").size(5000));
    adder.add_file_unordered(root, fsdb::RecordProperties("c").size(7));
    fsdb::compute_directory_sizes(db);
    adder.resolve();
  }

  check_all_sizes_sorted(db);
  BOOST_TEST(db.ordinal(fsdb::RecordAttribute::Size).size() == db.record_count());
  // a is now larger than b, which it was not before.
  BOOST_TEST(a.size(db) == 1005010u);
  BOOST_TEST(b.size(db) == 50u);
}

BOOST_AUTO_TEST_CASE(Ordinal_size_without_directory_sizes) {
  fsdb::DatabaseCreationInfo info;
  info.track_size_ordinal(true).include_directory_size(false);
  BOOST_TEST(info.track_size_ordinal());
  BOOST_TEST(info.file_columns().has_size());
  BOOST_TEST(!info.directory_columns().has_size());
  fsdb::Database db(info);
  BOOST_TEST(!db.directory_columns().has_size());

  fsdb::Directory const a = db.add_directory(db.root(), fsdb::RecordProperties("a"));
  fsdb::Directory const b = db.add_directory(a, fsdb::RecordProperties("b"));
  fsdb::File const big = db.add_file(a, fsdb::RecordProperties("big").size(1000));
  db.add_file(b, fsdb::RecordProperties("small").size(10));
  {
    auto adder = db.begin_bulk_add();
    adder.add_directory_unordered(b, fsdb::RecordProperties("c"));
    adder.add_file_unordered(b, fsdb::RecordProperties("mid").size(500));
    adder.resolve();
  }
  check_all_sizes_sorted(db);
  BOOST_TEST(db.ordinal(fsdb::RecordAttribute::Size).size() == db.record_count());

  // Directories sort before every file.
  auto const& ordinal = db.ordinal(fsdb::RecordAttribute::Size);
  auto const first_file = std::ranges::find_if(ordinal, [](fsdb::Record rec) {
    return !rec.is_directory();
  });
  BOOST_TEST(std::all_of(first_file, ordinal.end(), [](fsdb::Record rec) {
    return !rec.is_directory();
  }));

  db.set_size(big, 1);
  check_all_sizes_sorted(db);
  db.remove(big);
  check_all_sizes_sorted(db);
  BOOST_TEST(db.ordinal(fsdb::RecordAttribute::Size).size() == db.record_count());
}

BOOST_AUTO_TEST_CASE(Ordinal_removing_date_columns_untracks_their_ordinals) {
  DatabaseGenerator dgen;
  fsdb::Database db = dgen.build_recursive_with_ordinals(3, 3);
  std::size_t const records = db.record_count();
  db.remove_file_columns(fsdb::Columns::ModifiedDate);
  db.remove_directory_columns(fsdb::Columns::ModifiedDate);
  // Only the directories lose their created date, which is enough to lose
  // the order.
  db.remove_directory_columns(fsdb::Columns::CreatedDate);

  BOOST_TEST(!db.file_columns().has_modified());
  BOOST_TEST(!db.directory_columns().has_modified());
  BOOST_TEST(db.file_columns().has_created());
  BOOST_TEST(!db.directory_columns().has_created());
  BOOST_TEST(db.file_columns().has_accessed());
  BOOST_TEST(db.directory_columns().has_accessed());
  BOOST_TEST(!db.ordinal(fsdb::RecordAttribute::ModifiedDate).active());
  BOOST_TEST(!db.ordinal(fsdb::RecordAttribute::CreatedDate).active());
  BOOST_TEST(db.ordinal(fsdb::RecordAttribute::AccessedDate).active());
  BOOST_TEST(db.ordinal(fsdb::RecordAttribute::Size).active());
  BOOST_TEST(db.ordinal(fsdb::RecordAttribute::Name).active());
  BOOST_TEST(db.record_count() == records);
  check_all_sizes_sorted(db);

  // The database carries on without them.
  fsdb::Directory const dir = db.add_directory(
      db.root(),
      fsdb::RecordProperties("new").size(0).created(1).accessed(2));
  db.add_file(dir, fsdb::RecordProperties("f").size(5).created(1).accessed(2));
  BOOST_TEST(db.record_count() == records + 2);
  BOOST_TEST(
      db.ordinal(fsdb::RecordAttribute::AccessedDate).size() == db.record_count());
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(fsdb::RecordAttribute::AccessedDate),
          fsdb::RecordCompareAccessedDate(db)));
}

BOOST_AUTO_TEST_CASE(Ordinal_removing_either_size_column_untracks_size_ordinal) {
  DatabaseGenerator dgen;
  fsdb::Database db = dgen.build_recursive_with_ordinals(3, 3);
  db.remove_directory_columns(fsdb::Columns::Size);
  BOOST_TEST(db.file_columns().has_size());
  BOOST_TEST(!db.directory_columns().has_size());
  BOOST_TEST(!db.ordinal(fsdb::RecordAttribute::Size).active());

  // It can be tracked again with file sizes alone.
  db.generate_ordinal(fsdb::RecordAttribute::Size);
  BOOST_TEST(db.ordinal(fsdb::RecordAttribute::Size).size() == db.record_count());
  check_all_ordinals_sorted(db);

  db.remove_file_columns(fsdb::Columns::Size);
  BOOST_TEST(!db.file_columns().has_size());
  BOOST_TEST(!db.ordinal(fsdb::RecordAttribute::Size).active());
  check_all_ordinals_sorted(db);
}

BOOST_AUTO_TEST_CASE(Ordinal_removing_a_missing_column_does_nothing) {
  fsdb::Database db(fsdb::DatabaseCreationInfo().track_name_ordinal(true));
  db.add_file(db.root(), fsdb::RecordProperties("f").size(1));
  db.remove_file_columns(fsdb::Columns::CreatedDate);
  db.remove_directory_columns(fsdb::Columns::Size);
  BOOST_TEST(!db.file_columns().has_created());
  BOOST_TEST(db.ordinal(fsdb::RecordAttribute::Name).active());
  BOOST_TEST(db.record_count() == 1u);
  // Names and paths are always stored, so they aren't optional columns.
  BOOST_TEST(fsdb::Columns::of(fsdb::RecordAttribute::Name).empty());
  BOOST_TEST(!db.file_columns().has(fsdb::RecordAttribute::Path));
}

BOOST_AUTO_TEST_CASE(Ordinal_removing_a_column_empties_views_sorted_by_it) {
  DatabaseGenerator dgen;
  fsdb::Database db = dgen.build_recursive_with_ordinals(3, 3);
  db.untrack_ordinal(fsdb::RecordAttribute::CreatedDate);
  fsdb::View by_modified = db.make_view(fsdb::RecordAttribute::ModifiedDate);
  fsdb::View by_created = db.make_view(fsdb::RecordAttribute::CreatedDate);
  fsdb::View by_accessed = db.make_view(fsdb::RecordAttribute::AccessedDate);
  fsdb::View by_size = db.make_view(fsdb::RecordAttribute::Size);
  fsdb::View by_path = db.make_view(fsdb::RecordAttribute::Path);

  db.remove_file_columns(fsdb::Columns::ModifiedDate);
  db.remove_directory_columns(fsdb::Columns::CreatedDate);
  db.remove_directory_columns(fsdb::Columns::Size);

  // Sorted by an ordinal that's untracked, and by their own records.
  BOOST_TEST(!by_modified.valid());
  BOOST_TEST(!by_created.valid());
  BOOST_TEST(!by_size.valid());
  BOOST_TEST(by_accessed.valid());
  BOOST_TEST(by_accessed.size() == db.record_count());
  BOOST_TEST(by_path.valid());
  BOOST_TEST(by_path.size() == db.record_count());

  // A new view of the size sorts by file sizes alone.
  fsdb::View const resorted = db.make_view(fsdb::RecordAttribute::Size);
  BOOST_TEST(resorted.size() == db.record_count());
  BOOST_TEST(
      std::is_sorted(resorted.begin(), resorted.end(), fsdb::RecordCompareSize(db)));
}

BOOST_AUTO_TEST_CASE(Ordinal_find_goes_to_the_record_among_equivalent_records) {
  auto db = build_with_many_ties(10, 10);
  for(fsdb::Record rec : db.records()) {
    BOOST_REQUIRE(*db.ordinal(fsdb::RecordAttribute::Name).find(rec) == rec);
    BOOST_REQUIRE(*db.ordinal(fsdb::RecordAttribute::Size).find(rec) == rec);
  }
}

BOOST_AUTO_TEST_CASE(Ordinal_by_attribute_is_the_named_ordinal) {
  auto const db = DatabaseGenerator().build_recursive_with_ordinals(3, 3);
  BOOST_TEST(
      &db.ordinal(fsdb::RecordAttribute::Name) ==
      &db.ordinal(fsdb::RecordAttribute::Name));
  BOOST_TEST(
      &db.ordinal(fsdb::RecordAttribute::Path) ==
      &db.ordinal(fsdb::RecordAttribute::Path));
  BOOST_TEST(
      &db.ordinal(fsdb::RecordAttribute::Size) ==
      &db.ordinal(fsdb::RecordAttribute::Size));
  BOOST_TEST(
      &db.ordinal(fsdb::RecordAttribute::ModifiedDate) ==
      &db.ordinal(fsdb::RecordAttribute::ModifiedDate));
  BOOST_TEST(
      &db.ordinal(fsdb::RecordAttribute::CreatedDate) ==
      &db.ordinal(fsdb::RecordAttribute::CreatedDate));
  BOOST_TEST(
      &db.ordinal(fsdb::RecordAttribute::AccessedDate) ==
      &db.ordinal(fsdb::RecordAttribute::AccessedDate));
  BOOST_CHECK_THROW(db.ordinal(fsdb::RecordAttribute::None), std::invalid_argument);
  BOOST_CHECK_THROW(
      db.ordinal(fsdb::RecordAttribute::NumRecordAttributes),
      std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(Ordinal_untrack_and_generate_by_attribute) {
  using fsdb::RecordAttribute;
  auto db = DatabaseGenerator().build_recursive_with_ordinals(3, 3);

  // The path ordinal is always tracked, so it can't be untracked.
  BOOST_CHECK_THROW(db.untrack_ordinal(RecordAttribute::Path), std::invalid_argument);
  BOOST_CHECK_THROW(db.untrack_ordinal(RecordAttribute::None), std::invalid_argument);
  BOOST_CHECK_THROW(db.generate_ordinal(RecordAttribute::None), std::invalid_argument);

  std::array const attributes{
      RecordAttribute::Name,
      RecordAttribute::Size,
      RecordAttribute::ModifiedDate,
      RecordAttribute::CreatedDate,
      RecordAttribute::AccessedDate};
  for(auto const attribute : attributes) {
    BOOST_TEST_INFO("attribute " << static_cast<int>(attribute));
    BOOST_REQUIRE(!db.ordinal(attribute).empty());
    BOOST_TEST(db.ordinal(attribute).active());
    db.untrack_ordinal(attribute);
    BOOST_TEST(db.ordinal(attribute).empty());
    BOOST_TEST(!db.ordinal(attribute).active());
    db.generate_ordinal(attribute);
    BOOST_TEST(!db.ordinal(attribute).empty());
    BOOST_TEST(db.ordinal(attribute).active());
  }

  check_all_ordinals_sorted(db);

  // Generating the path ordinal again leaves it sorted.
  db.generate_ordinal(RecordAttribute::Path);
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(fsdb::RecordAttribute::Path),
          fsdb::RecordComparePath(db)));
}

BOOST_AUTO_TEST_SUITE_END()
