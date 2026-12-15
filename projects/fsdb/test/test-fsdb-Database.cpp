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
#define BOOST_TEST_MODULE fsdb
#include <algorithm>
#include <boost/archive/binary_iarchive.hpp>
#include <boost/archive/binary_oarchive.hpp>
#include <boost/preprocessor/comparison/not_equal.hpp>
#include <boost/preprocessor/control/iif.hpp>
#include <boost/preprocessor/logical/bool.hpp>
#include <boost/preprocessor/logical/compl.hpp>
#include <boost/serialization/version.hpp>
#include <boost/test/unit_test.hpp>
#include <boost/utility/string_view.hpp>
#include <ctime>
#include <sstream>
#include <string>

#include "DatabaseGenerator.hpp"
#include "OrdinalChecks.hpp"
#include "RecordCompare.hpp"
#include "fsdb/Algorithm.hpp"
#include "fsdb/Config.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Ordinal.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"

namespace {

// The nth of a range, which for a table that has had nothing removed is in the
// order the records were added.
template <typename Range>
auto nth(Range const& range, std::size_t n) {
  return *std::next(range.begin(), static_cast<std::ptrdiff_t>(n));
}

// Whether the name ordering considers the records equivalent. Equivalent
// records are in no order that tests should depend on, so a record that is
// first or last by name may be any of those equivalent to it.
bool same_name_order(fsdb::Database const& db, fsdb::Record a, fsdb::Record b) {
  fsdb::RecordCompareName compare(db);
  return !compare(a, b) && !compare(b, a);
}

void verify_ordinals(fsdb::Database const& db) {
  using namespace fsdb;
  using std::ranges::is_sorted;
  BOOST_TEST(is_sorted(
      db.ordinal(fsdb::RecordAttribute::AccessedDate),
      RecordCompareAccessedDate(db)));
  BOOST_TEST(is_sorted(
      db.ordinal(fsdb::RecordAttribute::CreatedDate),
      RecordCompareCreatedDate(db)));
  BOOST_TEST(is_sorted(
      db.ordinal(fsdb::RecordAttribute::ModifiedDate),
      RecordCompareModifiedDate(db)));
  BOOST_TEST(
      is_sorted(db.ordinal(fsdb::RecordAttribute::Size), RecordCompareSize(db)));
  BOOST_TEST(
      is_sorted(db.ordinal(fsdb::RecordAttribute::Name), RecordCompareName(db)));
  BOOST_TEST(
      is_sorted(db.ordinal(fsdb::RecordAttribute::Path), RecordComparePath(db)));
  ordinal_checks::check_tie_order(db);
}

} // namespace

// Database.hpp writes out what BOOST_CLASS_VERSION would, so that it doesn't
// need Boost.Serialization. With Boost.Serialization's own header included,
// it has to give the same version, or files saved would be read as older.
static_assert(boost::serialization::version<fsdb::Database>::value == 2);

BOOST_AUTO_TEST_CASE(Database_add_files) {
  using namespace fsdb;
  Database db;
  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));
  File const a = db.add_file(root, RecordProperties("a"));
  File const b = db.add_file(root, RecordProperties("b"));
  File c = db.add_file(root, RecordProperties("c"));
  BOOST_TEST(root.name(db) == "root");
  BOOST_TEST(a.name(db) == "a");
  BOOST_TEST(b.name(db) == "b");
  BOOST_TEST(c.name(db) == "c");
}

BOOST_AUTO_TEST_CASE(Database_add_directories) {
  using namespace fsdb;
  Database db;
  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));
  Directory const a = db.add_directory(root, RecordProperties("a"));
  Directory const b = db.add_directory(root, RecordProperties("b"));
  Directory c = db.add_directory(root, RecordProperties("c"));
  BOOST_TEST(root.name(db) == "root");
  BOOST_TEST(a.name(db) == "a");
  BOOST_TEST(b.name(db) == "b");
  BOOST_TEST(c.name(db) == "c");
}

BOOST_AUTO_TEST_CASE(Database_ordinals, *boost::unit_test::depends_on("FindRecords")) {
  using namespace fsdb;
  Database db(fsdb::DatabaseCreationInfo().track_name_ordinal(true));
  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));
  Directory const a = db.add_directory(root, RecordProperties("a"));
  Directory const b2 = db.add_directory(a, RecordProperties("b2"));
  Directory const b1 = db.add_directory(a, RecordProperties("b1"));
  Directory const c4 = db.add_directory(b1, RecordProperties("c4"));
  Directory const c2 = db.add_directory(b1, RecordProperties("c2"));
  Directory const c3 = db.add_directory(b2, RecordProperties("c3"));
  Directory const c1 = db.add_directory(b1, RecordProperties("c1"));
  db.add_file(c2, RecordProperties("f4"));
  db.add_file(c1, RecordProperties("f2"));
  db.add_file(c2, RecordProperties("f3"));
  db.add_file(c4, RecordProperties("f8"));
  db.add_file(c1, RecordProperties("f1"));
  db.add_file(c4, RecordProperties("f7"));
  db.add_file(c3, RecordProperties("f6"));
  db.add_file(c3, RecordProperties("f5"));

  Ordinal const& names = db.ordinal(fsdb::RecordAttribute::Name);
  auto it = names.begin();
  BOOST_TEST(it->name(db) == "a");
  ++it;
  BOOST_TEST(it->name(db) == "b1");
  ++it;
  BOOST_TEST(it->name(db) == "b2");
  ++it;
  BOOST_TEST(it->name(db) == "c1");
  ++it;
  BOOST_TEST(it->name(db) == "c2");
  ++it;
  BOOST_TEST(it->name(db) == "c3");
  ++it;
  BOOST_TEST(it->name(db) == "c4");
  ++it;
  BOOST_TEST(it->name(db) == "f1");
  ++it;
  BOOST_TEST(it->name(db) == "f2");
  ++it;
  BOOST_TEST(it->name(db) == "f3");
  ++it;
  BOOST_TEST(it->name(db) == "f4");
  ++it;
  BOOST_TEST(it->name(db) == "f5");
  ++it;
  BOOST_TEST(it->name(db) == "f6");
  ++it;
  BOOST_TEST(it->name(db) == "f7");
  ++it;
  BOOST_TEST(it->name(db) == "f8");
  ++it;
  BOOST_TEST(it->name(db) == "root");
  ++it;

  Ordinal const& paths = db.ordinal(fsdb::RecordAttribute::Path);
  it = paths.begin();
  BOOST_TEST(it->name(db) == "root");
  ++it;
  BOOST_TEST(it->name(db) == "a");
  ++it;
  BOOST_TEST(it->name(db) == "b1");
  ++it;
  BOOST_TEST(it->name(db) == "c1");
  ++it;
  BOOST_TEST(it->name(db) == "f1");
  ++it;
  BOOST_TEST(it->name(db) == "f2");
  ++it;
  BOOST_TEST(it->name(db) == "c2");
  ++it;
  BOOST_TEST(it->name(db) == "f3");
  ++it;
  BOOST_TEST(it->name(db) == "f4");
  ++it;
  BOOST_TEST(it->name(db) == "c4");
  ++it;
  BOOST_TEST(it->name(db) == "f7");
  ++it;
  BOOST_TEST(it->name(db) == "f8");
  ++it;
  BOOST_TEST(it->name(db) == "b2");
  ++it;
  BOOST_TEST(it->name(db) == "c3");
  ++it;
  BOOST_TEST(it->name(db) == "f5");
  ++it;
  BOOST_TEST(it->name(db) == "f6");
  ++it;
}

BOOST_AUTO_TEST_CASE(Database_remove_file) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);
  db.remove(nth(db.files(), 2));
  verify_ordinals(db);
}

BOOST_AUTO_TEST_CASE(Database_remove_directory) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);
  Directory const dir_to_remove = nth(db.directories(), 3);
  BOOST_REQUIRE(dir_to_remove.name(db) == "aaa");
  // Usually the filesystem will remove the descendants first,
  // so we simulate that here.
  // Removing a file leaves the others where they are, so the next is always
  // first.
  BOOST_REQUIRE(nth(db.files(), 0).name(db) == "aaafa");
  db.remove(nth(db.files(), 0));
  BOOST_REQUIRE(nth(db.files(), 0).name(db) == "aaafb");
  db.remove(nth(db.files(), 0));
  BOOST_REQUIRE(nth(db.files(), 0).name(db) == "aaafc");
  db.remove(nth(db.files(), 0));
  BOOST_REQUIRE(descendants(db, dir_to_remove).empty());
  db.remove(dir_to_remove);
  verify_ordinals(db);
}

BOOST_AUTO_TEST_CASE(Database_remove_directory_tree) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);

  auto const find_directory = [&db](std::string const& path) {
    for(Directory dir : db.directories()) {
      if(dir.path(db) == path) {
        return dir;
      }
    }
    return Directory();
  };

  auto const total = db.file_count() + db.directory_count();
  Directory const tree = find_directory("root/a");
  BOOST_REQUIRE(tree != Directory());
  auto const in_tree = descendant_count(db, tree) + 1;
  BOOST_REQUIRE(in_tree > 1);

  db.remove_tree(tree);
  verify_ordinals(db);
  BOOST_TEST(db.file_count() + db.directory_count() == total - in_tree);
  BOOST_TEST(find_directory("root/a") == Directory());
  BOOST_TEST(find_directory("root/a/aa") == Directory());
  BOOST_TEST(find_directory("root/b") != Directory());
  for(File file : db.files()) {
    BOOST_TEST(file.path(db).string().rfind("root/a/", 0) != 0);
  }

  // A tree below the one we just removed, and the root of what's left.
  Directory const nested = find_directory("root/b/bb");
  BOOST_REQUIRE(nested != Directory());
  db.remove_tree(nested);
  verify_ordinals(db);
  BOOST_TEST(find_directory("root/b/bb") == Directory());
  BOOST_TEST(find_directory("root/b/ba") != Directory());

  // An empty directory is just removed.
  Directory leaf = find_directory("root/b/ba/baa");
  BOOST_REQUIRE(leaf != Directory());
  db.remove_tree(leaf);
  verify_ordinals(db);
  BOOST_TEST(find_directory("root/b/ba/baa") == Directory());
}

BOOST_AUTO_TEST_CASE(Database_move_file) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);
  File const file_to_move = nth(db.files(), 2);
  auto original_path = file_to_move.path(db);
  auto const original_parent = file_to_move.parent(db);
  BOOST_TEST(original_path == "root/a/aa/aaa/aaafc");
  db.move(file_to_move, nth(db.directories(), 2));
  auto new_path = file_to_move.path(db);
  BOOST_TEST(new_path == "root/a/aa/aaafc");
  verify_ordinals(db);
  // Make sure we can move both directions
  db.move(file_to_move, original_parent);
  new_path = file_to_move.path(db);
  BOOST_TEST(new_path == original_path);
  verify_ordinals(db);
}

BOOST_AUTO_TEST_CASE(Database_move_directory) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);
  Directory const dir_to_move = nth(db.directories(), 5);
  auto original_path = dir_to_move.path(db);
  auto const original_parent = dir_to_move.parent(db);
  BOOST_TEST(original_path == "root/a/aa/aac");
  db.move(dir_to_move, nth(db.directories(), 8));
  auto new_path = dir_to_move.path(db);
  BOOST_TEST(new_path == "root/a/ab/abb/aac");
  verify_ordinals(db);
  // Make sure we can move both directions
  db.move(dir_to_move, original_parent);
  new_path = dir_to_move.path(db);
  BOOST_TEST(new_path == original_path);
  verify_ordinals(db);
}

BOOST_AUTO_TEST_CASE(Database_rename_file) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);
  File const file = nth(db.files(), 2);

  // Make sure we can move from the middle to the end
  db.rename(file, "zaaafc");
  BOOST_TEST(file.name(db) == "zaaafc");
  BOOST_TEST(
      same_name_order(db, db.ordinal(fsdb::RecordAttribute::Name).back(), file));
  verify_ordinals(db);

  // Make sure we can move from the end to the front.
  db.rename(file, "A");
  BOOST_TEST(file.name(db) == "A");
  BOOST_TEST(
      same_name_order(db, db.ordinal(fsdb::RecordAttribute::Name).front(), file));
  verify_ordinals(db);

  // Make sure we can move from the front to the end.
  db.rename(file, "zaafc");
  BOOST_TEST(file.name(db) == "zaafc");
  BOOST_TEST(
      same_name_order(db, db.ordinal(fsdb::RecordAttribute::Name).back(), file));
  verify_ordinals(db);

  // Make sure we can move from the end to the middle
  db.rename(file, "aab2fc");
  BOOST_TEST(file.name(db) == "aab2fc");
  verify_ordinals(db);

  // Make sre we can move from the middle to further down the middle.
  db.rename(file, "aac2fc");
  BOOST_TEST(file.name(db) == "aac2fc");
  verify_ordinals(db);

  // Make sure we can move from the middle to further up the middle.
  db.rename(file, "aaafc");
  BOOST_TEST(file.name(db) == "aaafc");
  verify_ordinals(db);
}

BOOST_AUTO_TEST_CASE(Database_rename_directory) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(5, 3);
  auto const children = fsdb::children(db, *db.directories().begin());
  std::vector<Record> top_level_dirs(children.begin(), children.end());
  Directory const directory = top_level_dirs[1].as_directory();

  // Make sure we can move from the middle to the end
  db.rename(directory, "z");
  BOOST_TEST(directory.name(db) == "z");
  BOOST_TEST(
      same_name_order(db, db.ordinal(fsdb::RecordAttribute::Name).back(), directory));
  verify_ordinals(db);

  // Make sure we can move from the end to the front.
  db.rename(directory, "A");
  BOOST_TEST(directory.name(db) == "A");
  BOOST_TEST(
      same_name_order(db, db.ordinal(fsdb::RecordAttribute::Name).front(), directory));
  verify_ordinals(db);

  // Make sure we can move from the front to the end.
  db.rename(directory, "z");
  BOOST_TEST(directory.name(db) == "z");
  BOOST_TEST(
      same_name_order(db, db.ordinal(fsdb::RecordAttribute::Name).back(), directory));
  verify_ordinals(db);

  // Make sure we can move from the end to the middle
  db.rename(directory, "b2");
  BOOST_TEST(directory.name(db) == "b2");
  verify_ordinals(db);

  // Make sre we can move from the middle to further down the middle.
  db.rename(directory, "d2");
  BOOST_TEST(directory.name(db) == "d2");
  verify_ordinals(db);

  // Make sure we can move from the middle to further up the middle.
  db.rename(directory, "b2");
  BOOST_TEST(directory.name(db) == "b2");
  verify_ordinals(db);
}

BOOST_AUTO_TEST_CASE(Database_resize_file) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);
  File file = nth(db.files(), 2);
  std::uint64_t size = file.size(db);
  db.set_size(file, size + 3);
  BOOST_TEST(file.size(db) == size + 3);
  verify_ordinals(db);
}

BOOST_AUTO_TEST_CASE(Database_resize_directory) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);
  Directory directory = nth(db.directories(), 2);
  std::uint64_t size = directory.size(db);
  db.set_size(directory, size + 3);
  BOOST_TEST(directory.size(db) == size + 3);
  verify_ordinals(db);
}

BOOST_AUTO_TEST_CASE(Database_access_file) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);
  File file = nth(db.files(), 2);
  std::time_t time = file.accessed(db);
  db.set_accessed(file, time + 3);
  BOOST_TEST(file.accessed(db) == time + 3);
  verify_ordinals(db);
}

BOOST_AUTO_TEST_CASE(Database_access_directory) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);
  Directory directory = nth(db.directories(), 2);
  std::time_t time = directory.accessed(db);
  db.set_accessed(directory, time + 3);
  BOOST_TEST(directory.accessed(db) == time + 3);
  verify_ordinals(db);
}

BOOST_AUTO_TEST_CASE(Database_modify_file) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);
  File file = nth(db.files(), 2);
  std::time_t time = file.modified(db);
  db.set_modified(file, time + 3);
  BOOST_TEST(file.modified(db) == time + 3);
  verify_ordinals(db);
}

BOOST_AUTO_TEST_CASE(Database_modify_directory) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);
  Directory directory = nth(db.directories(), 2);
  std::time_t time = directory.modified(db);
  db.set_modified(directory, time + 3);
  BOOST_TEST(directory.modified(db) == time + 3);
  verify_ordinals(db);
}

BOOST_AUTO_TEST_CASE(Database_serialise) {
  using namespace fsdb;

  DatabaseGenerator builder;
  Database dbs = builder.build_recursive_with_ordinals(3, 3);

  std::stringstream ssource;
  boost::archive::binary_oarchive oar(ssource);
  oar << dbs;
  std::string serialised_source = ssource.str();

  Database dbt;
  boost::archive::binary_iarchive iar(ssource);
  iar >> dbt;

  // A binary archive reads exactly what was written, so check that nothing
  // is left over.
  BOOST_TEST(ssource.peek() == std::stringstream::traits_type::eof());
  BOOST_TEST(!ssource.bad());
  verify_ordinals(dbt);

  // Ids are kept, so records compare with the record of the same id.
  auto const records_equal = [&dbt, &dbs](Record a, Record b) {
    return a == b && a.name(dbt) == b.name(dbs) && a.parent(dbt) == b.parent(dbs);
  };

  auto const size_equal = [&dbt, &dbs](auto a, auto b) {
    return a.size(dbt) == b.size(dbs);
  };

  auto const modified_equal = [&dbt, &dbs](auto a, auto b) {
    return a.modified(dbt) == b.modified(dbs);
  };

  auto const accessed_equal = [&dbt, &dbs](auto a, auto b) {
    return a.accessed(dbt) == b.accessed(dbs);
  };

  auto const created_equal = [&dbt, &dbs](auto a, auto b) {
    return a.created(dbt) == b.created(dbs);
  };

  // clang-format off
  BOOST_TEST(dbt.file_count() == dbs.file_count());
  BOOST_TEST(dbt.directory_count() == dbs.directory_count());
  BOOST_TEST(dbt.ordinal(fsdb::RecordAttribute::Name).size() == dbs.ordinal(fsdb::RecordAttribute::Name).size());
  BOOST_TEST(dbt.ordinal(fsdb::RecordAttribute::Path).size() == dbs.ordinal(fsdb::RecordAttribute::Path).size());
  BOOST_TEST(dbt.ordinal(fsdb::RecordAttribute::Size).size() == dbs.ordinal(fsdb::RecordAttribute::Size).size());
  BOOST_TEST(dbt.ordinal(fsdb::RecordAttribute::CreatedDate).size() == dbs.ordinal(fsdb::RecordAttribute::CreatedDate).size());
  BOOST_TEST(dbt.ordinal(fsdb::RecordAttribute::AccessedDate).size() == dbs.ordinal(fsdb::RecordAttribute::AccessedDate).size());
  BOOST_TEST(dbt.ordinal(fsdb::RecordAttribute::ModifiedDate).size() == dbs.ordinal(fsdb::RecordAttribute::ModifiedDate).size());

  BOOST_TEST(std::ranges::equal(dbt.files(), dbs.files(), records_equal));
  BOOST_TEST(std::ranges::equal(dbt.directories(), dbs.directories(), records_equal));
  BOOST_TEST(std::ranges::equal(dbt.ordinal(fsdb::RecordAttribute::Name), dbs.ordinal(fsdb::RecordAttribute::Name), records_equal));
  BOOST_TEST(std::ranges::equal(dbt.ordinal(fsdb::RecordAttribute::Path), dbs.ordinal(fsdb::RecordAttribute::Path), records_equal));
  BOOST_TEST(std::ranges::equal(dbt.ordinal(fsdb::RecordAttribute::Size), dbs.ordinal(fsdb::RecordAttribute::Size), records_equal));
  BOOST_TEST(std::ranges::equal(dbt.ordinal(fsdb::RecordAttribute::CreatedDate), dbs.ordinal(fsdb::RecordAttribute::CreatedDate), records_equal));
  BOOST_TEST(std::ranges::equal(dbt.ordinal(fsdb::RecordAttribute::AccessedDate), dbs.ordinal(fsdb::RecordAttribute::AccessedDate), records_equal));
  BOOST_TEST(std::ranges::equal(dbt.ordinal(fsdb::RecordAttribute::ModifiedDate), dbs.ordinal(fsdb::RecordAttribute::ModifiedDate), records_equal));

  BOOST_TEST(dbt.file_columns().has_size() == dbs.file_columns().has_size());
  BOOST_TEST(dbt.file_columns().has_created() == dbs.file_columns().has_created());
  BOOST_TEST(dbt.file_columns().has_accessed() == dbs.file_columns().has_accessed());
  BOOST_TEST(dbt.file_columns().has_modified() == dbs.file_columns().has_modified());
  BOOST_TEST(dbt.directory_columns().has_size() == dbs.directory_columns().has_size());
  BOOST_TEST(dbt.directory_columns().has_created() == dbs.directory_columns().has_created());
  BOOST_TEST(dbt.directory_columns().has_accessed() == dbs.directory_columns().has_accessed());
  BOOST_TEST(dbt.directory_columns().has_modified() == dbs.directory_columns().has_modified());

  BOOST_TEST(std::ranges::equal(dbt.files(), dbs.files(), size_equal));
  BOOST_TEST(std::ranges::equal(dbt.directories(), dbs.directories(), size_equal));
  BOOST_TEST(std::ranges::equal(dbt.files(), dbs.files(), modified_equal));
  BOOST_TEST(std::ranges::equal(dbt.directories(), dbs.directories(), modified_equal));
  BOOST_TEST(std::ranges::equal(dbt.files(), dbs.files(), accessed_equal));
  BOOST_TEST(std::ranges::equal(dbt.directories(), dbs.directories(), accessed_equal));
  BOOST_TEST(std::ranges::equal(dbt.files(), dbs.files(), created_equal));
  BOOST_TEST(std::ranges::equal(dbt.directories(), dbs.directories(), created_equal));
  // clang-format on

  std::stringstream starget;
  boost::archive::binary_oarchive oar2(starget);
  oar2 << dbt;
  BOOST_TEST(serialised_source == starget.str());
}

BOOST_AUTO_TEST_CASE(Database_find_by_path) {
  using namespace fsdb;
  Database db;
  Directory root = db.add_directory(db.root(), RecordProperties("root"));
  // Names that sort between each other, and repeat in different branches.
  Directory a = db.add_directory(root, RecordProperties("a"));
  Directory a_space = db.add_directory(root, RecordProperties("a b"));
  Directory ab = db.add_directory(root, RecordProperties("ab"));
  Directory a_a = db.add_directory(a, RecordProperties("a"));
  Directory ab_a = db.add_directory(ab, RecordProperties("a"));
  File a_file = db.add_file(a, RecordProperties("file"));
  File a_a_file = db.add_file(a_a, RecordProperties("file"));
  File ab_a_file = db.add_file(ab_a, RecordProperties("file"));
  File root_ab_txt = db.add_file(root, RecordProperties("ab.txt"));

  BOOST_TEST(db.find_directory("root") == root);
  BOOST_TEST(db.find_directory("root/a") == a);
  BOOST_TEST(db.find_directory("root/a b") == a_space);
  BOOST_TEST(db.find_directory("root/ab") == ab);
  BOOST_TEST(db.find_directory("root/a/a") == a_a);
  BOOST_TEST(db.find_directory("root/ab/a") == ab_a);
  BOOST_TEST(db.find_file("root/a/file") == a_file);
  BOOST_TEST(db.find_file("root/a/a/file") == a_a_file);
  BOOST_TEST(db.find_file("root/ab/a/file") == ab_a_file);
  BOOST_TEST(db.find_file("root/ab.txt") == root_ab_txt);

  // Trailing separators name the same directory.
  BOOST_TEST(db.find_directory("root/ab/") == ab);

  // The record has to be the kind asked for.
  BOOST_TEST(!db.find_file("root/a"));
  BOOST_TEST(db.find_directory("root/a/file") == Directory());

  // Paths that aren't in the database, including ones that would sort
  // first, last, and between records.
  BOOST_TEST(db.find_directory("") == Directory());
  BOOST_TEST(db.find_directory("aaa") == Directory());
  BOOST_TEST(db.find_directory("zzz") == Directory());
  BOOST_TEST(db.find_directory("root/aa") == Directory());
  BOOST_TEST(db.find_directory("root/a/b") == Directory());
  BOOST_TEST(db.find_file("root/a/a/file/more") == File());
  BOOST_TEST(db.find_directory("a") == Directory());
}

BOOST_AUTO_TEST_CASE(Database_find_every_record_by_path) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database const db = builder.build_recursive(4, 3);
  for(File file : db.files()) {
    BOOST_TEST(db.find_file(file.path(db)) == file);
  }
  for(Directory dir : db.directories()) {
    BOOST_TEST(db.find_directory(dir.path(db)) == dir);
  }
}
