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
#include <boost/archive/binary_iarchive.hpp>
#include <boost/archive/binary_oarchive.hpp>
#include <boost/filesystem.hpp>
#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "Access.hpp"
#include "DatabaseGenerator.hpp"
#include "OrdinalChecks.hpp"
#include "RecordCompare.hpp"
#include "fsdb/Algorithm.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/RecordCollector.hpp"

namespace {

fsdb::DatabaseCreationInfo all_ordinals() {
  fsdb::DatabaseCreationInfo info;
  info.track_name_ordinal(true)
      .track_size_ordinal(true)
      .track_created_ordinal(true)
      .track_accessed_ordinal(true)
      .track_modified_ordinal(true);
  return info;
}

fsdb::RecordProperties props(std::string const& name, int value) {
  return fsdb::RecordProperties(name)
      .size(value % 7)
      .created(value % 5)
      .accessed(value % 3)
      .modified(value % 11);
}

void check_ordinals(fsdb::Database const& db) {
  using namespace fsdb;
  for(auto const attribute :
      {RecordAttribute::Name,
       RecordAttribute::Path,
       RecordAttribute::Size,
       RecordAttribute::CreatedDate,
       RecordAttribute::AccessedDate,
       RecordAttribute::ModifiedDate}) {
    BOOST_TEST_INFO("attribute " << static_cast<int>(attribute));
    BOOST_TEST(db.ordinal(attribute).size() == db.record_count());
  }
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(RecordAttribute::Name),
          RecordCompareName(db)));
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(RecordAttribute::Path),
          RecordComparePath(db)));
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(RecordAttribute::Size),
          RecordCompareSize(db)));
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(RecordAttribute::CreatedDate),
          RecordCompareCreatedDate(db)));
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(RecordAttribute::AccessedDate),
          RecordCompareAccessedDate(db)));
  BOOST_TEST(
      std::ranges::is_sorted(
          db.ordinal(RecordAttribute::ModifiedDate),
          RecordCompareModifiedDate(db)));
  ordinal_checks::check_tie_order(db);
}

} // namespace

BOOST_AUTO_TEST_SUITE(StableIds)

BOOST_AUTO_TEST_CASE(root_and_null) {
  using namespace fsdb;
  Database db;
  BOOST_TEST(static_cast<bool>(db.root()));
  BOOST_TEST(db.contains(db.root()));
  BOOST_TEST(db.root().exists(db));
  BOOST_TEST(!db.contains(File()));
  BOOST_TEST(!db.contains(Directory()));
  BOOST_TEST(!db.contains(Record()));
  BOOST_TEST(db.record_count() == 0u);
  BOOST_TEST(db.files().empty());
  BOOST_TEST(db.directories().empty());

  std::ostringstream out;
  out << db.root();
  BOOST_TEST(out.str() == "D1");

  // The root's parent is null, which the walks up the tree stop at.
  Directory const d = db.add_directory(db.root(), RecordProperties("d"));
  BOOST_TEST(!db.root().parent(db));
  BOOST_TEST(!is_ancestor_of(db, d, db.root()));
  BOOST_TEST(depth(db, db.root()) == 0u);
  BOOST_TEST(ancestors(db, db.root()).empty());
  BOOST_TEST(common_ancestor(db, db.root(), d) == db.root());
  db.remove(d);

  BOOST_TEST(!db.find_file("missing"));
  BOOST_TEST(!db.find_directory("missing"));
  BOOST_TEST(!db.find_record("missing"));
}

BOOST_AUTO_TEST_CASE(ids_survive_other_changes) {
  using namespace fsdb;
  Database db(all_ordinals());
  std::mt19937 rng(5);
  Directory top = db.add_directory(db.root(), props("top", 0));
  File const kept_file = db.add_file(top, props("kept", 1));
  Directory kept_dir = db.add_directory(top, props("kept_dir", 2));

  std::vector<File> others;
  for(int i = 0; i < 10000; ++i) {
    bool const add = others.empty() ||
                     std::uniform_int_distribution<>(0, 2)(rng) != 0;
    if(add) {
      others.push_back(db.add_file(kept_dir, props("f" + std::to_string(i), i)));
    }
    else {
      auto const at = std::uniform_int_distribution<std::size_t>(
          0,
          others.size() - 1)(rng);
      db.remove(others[at]);
      others[at] = others.back();
      others.pop_back();
    }
  }

  BOOST_TEST(kept_file.exists(db));
  BOOST_TEST(kept_file.name(db) == "kept");
  BOOST_TEST(kept_file.parent(db) == top);
  BOOST_TEST(kept_dir.name(db) == "kept_dir");
  BOOST_TEST(kept_file.path(db).string() == "top/kept");
  BOOST_TEST(db.file_count() == others.size() + 1);
  for(File file : others) {
    BOOST_TEST_REQUIRE(file.exists(db));
    BOOST_TEST_REQUIRE(file.parent(db) == kept_dir);
  }
  check_ordinals(db);
}

BOOST_AUTO_TEST_CASE(removed_slots_are_reused) {
  using namespace fsdb;
  Database db;
  Directory const dir = db.add_directory(db.root(), RecordProperties("d"));
  File const a = db.add_file(dir, RecordProperties("a"));
  File b = db.add_file(dir, RecordProperties("b"));
  File const c = db.add_file(dir, RecordProperties("c"));

  db.remove(b);
  BOOST_TEST(!b.exists(db));
  BOOST_TEST(!db.contains(Record(b)));
  BOOST_TEST(a.exists(db));
  BOOST_TEST(c.exists(db));
  BOOST_TEST(db.file_count() == 2u);

  // The new file takes the free slot, so the old id now names it.
  File d = db.add_file(dir, RecordProperties("d"));
  BOOST_TEST(d == b);
  BOOST_TEST(d.name(db) == "d");

  Directory sub = db.add_directory(dir, RecordProperties("sub"));
  db.remove(sub);
  BOOST_TEST(!sub.exists(db));
  Directory again = db.add_directory(dir, RecordProperties("again"));
  BOOST_TEST(again == sub);
  BOOST_TEST(Record(d) != Record(again));
}

BOOST_AUTO_TEST_CASE(remove_tree_keeps_other_ids) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(3, 3);
  std::map<Record, std::string> paths;
  Directory const a = db.find_directory("root/a");
  BOOST_REQUIRE(a);
  for(Record rec : db.records()) {
    if(!is_ancestor_of(db, a, rec) && rec != Record(a)) {
      paths[rec] = rec.path(db).string();
    }
  }

  db.remove_tree(a);
  BOOST_TEST(!a.exists(db));
  BOOST_TEST(db.record_count() == paths.size());
  for(auto const& [rec, path] : paths) {
    BOOST_TEST_REQUIRE(rec.exists(db));
    BOOST_TEST_REQUIRE(rec.path(db).string() == path);
  }
  check_ordinals(db);
}

BOOST_AUTO_TEST_CASE(abort_returns_slots) {
  using namespace fsdb;
  auto const temp = boost::filesystem::temp_directory_path() /
                    boost::filesystem::unique_path("fsdb-abort-%%%%-%%%%");
  boost::filesystem::create_directories(temp / "sub");
  for(char const* name : {"a", "b", "sub/c"}) {
    std::ofstream((temp / name).string()) << name;
  }

  // Collectors add directories without sizes, which are computed once their
  // contents are in.
  Database db(all_ordinals());
  Directory const dir = db.add_directory(db.root(), props("d", 0));
  File const removed = db.add_file(dir, props("removed", 1));
  db.add_file(dir, props("kept", 2));
  // A free slot, which the collected records take before adding to the end.
  db.remove(removed);
  auto const files = db.file_count();
  auto const directories = db.directory_count();

  {
    auto adder = db.begin_bulk_add();
    RecordCollector collector(adder);
    collector.collect_path(temp.string());
    BOOST_TEST(removed.exists(db));
    BOOST_TEST(db.file_count() > files);
    collector.abort();
  }

  BOOST_TEST(db.file_count() == files);
  BOOST_TEST(db.directory_count() == directories);
  BOOST_TEST(!removed.exists(db));
  BOOST_TEST(!db.find_directory(temp.string()));
  check_ordinals(db);
  boost::filesystem::remove_all(temp);
}

BOOST_AUTO_TEST_CASE(serialise_with_free_slots) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database source = builder.build_recursive_with_ordinals(3, 3);
  std::vector<Record> const all(source.records().begin(), source.records().end());
  // Remove every third file, leaving free slots throughout.
  std::vector<File> files(source.files().begin(), source.files().end());
  for(std::size_t i = 0; i < files.size(); i += 3) {
    source.remove(files[i]);
  }

  std::stringstream stream;
  {
    boost::archive::binary_oarchive out(stream);
    out << source;
  }
  Database target;
  {
    boost::archive::binary_iarchive in(stream);
    in >> target;
  }

  BOOST_TEST(target.record_count() == source.record_count());
  for(Record const rec : all) {
    BOOST_TEST_REQUIRE(target.contains(rec) == source.contains(rec));
    if(source.contains(rec)) {
      BOOST_TEST_REQUIRE(target.contains(rec));
      BOOST_TEST_REQUIRE(rec.path(target).string() == rec.path(source).string());
    }
  }
  check_ordinals(target);

  // The free slots come back too, and are reused the same way.
  File a = source.add_file(source.root(), props("new", 1));
  File b = target.add_file(target.root(), props("new", 1));
  BOOST_TEST(a == b);
  BOOST_TEST((!files[0].exists(target) || files[0] == b));
}

BOOST_AUTO_TEST_CASE(compact_remaps_ids) {
  using namespace fsdb;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(4, 3);
  std::vector<File> files(db.files().begin(), db.files().end());
  std::vector<Directory> leaves;
  for(Directory dir : db.directories()) {
    if(descendants(db, dir).empty()) {
      leaves.push_back(dir);
    }
  }
  for(std::size_t i = 0; i < files.size(); i += 2) {
    db.remove(files[i]);
  }

  std::map<Record, std::string> before;
  for(Record rec : db.records()) {
    before[rec] = rec.path(db).string();
  }

  Remap const remap = db.compact();
  BOOST_TEST(!db.should_compact());
  BOOST_TEST(db.record_count() == before.size());
  for(auto const& [old_rec, path] : before) {
    Record now = remap(old_rec);
    BOOST_TEST_REQUIRE(static_cast<bool>(now));
    BOOST_TEST_REQUIRE(now.is_file() == old_rec.is_file());
    BOOST_TEST_REQUIRE(now.path(db).string() == path);
  }
  // Removed records have no new id.
  BOOST_TEST(!remap(files[0]));
  BOOST_TEST(remap(db.root()) == db.root());
  check_ordinals(db);

  // The database works as usual afterwards.
  File added = db.add_file(db.root(), props("after", 1));
  BOOST_TEST(added.path(db).string() == "after");
  check_ordinals(db);
}

BOOST_AUTO_TEST_CASE(should_compact_thresholds) {
  using namespace fsdb;
  Database db;
  std::vector<File> files;
  {
    auto adder = db.begin_bulk_add();
    for(int i = 0; i < 400000; ++i) {
      std::string const name = std::to_string(i);
      files.push_back(adder.add_file_unordered(db.root(), RecordProperties(name)));
    }
  }
  BOOST_TEST(!db.should_compact());

  // Fewer free slots than the minimum, even though it's well over a fifth of
  // a smaller table.
  Database small;
  std::vector<File> small_files;
  for(int i = 0; i < 100; ++i) {
    std::string const name = std::to_string(i);
    small_files.push_back(small.add_file(small.root(), RecordProperties(name)));
  }
  for(int i = 0; i < 90; ++i) {
    small.remove(small_files[i]);
  }
  BOOST_TEST(!small.should_compact());

  // 70,000 free is over the minimum but under a fifth of 400,000.
  for(int i = 0; i < 70000; ++i) {
    db.remove(files[i]);
  }
  BOOST_TEST(!db.should_compact());

  // 90,000 is over both.
  for(int i = 70000; i < 90000; ++i) {
    db.remove(files[i]);
  }
  BOOST_TEST(db.should_compact());
  db.compact();
  BOOST_TEST(!db.should_compact());
  BOOST_TEST(db.file_count() == 310000u);
}

// Random adds, removes, renames, moves and compactions, checked after every
// step against a model of what each id should name.
BOOST_AUTO_TEST_CASE(random_changes_match_a_model) {
  using namespace fsdb;
  Database db(all_ordinals());
  std::mt19937 rng(17);
  struct Model {
    std::string name;
    Directory parent;
  };
  std::map<Record, Model> model;
  std::vector<Directory> dirs{db.root()};
  int counter = 0;
  auto pick = [&](std::size_t n) {
    return std::uniform_int_distribution<std::size_t>(0, n - 1)(rng);
  };
  auto const any_record = [&] {
    auto it = model.begin();
    std::advance(it, static_cast<std::ptrdiff_t>(pick(model.size())));
    return it->first;
  };
  // Whether a record in the directory already has the name, which siblings
  // mustn't share.
  auto taken = [&](Directory parent, std::string const& name) {
    return std::ranges::any_of(model, [&](auto const& entry) {
      return entry.second.parent == parent && entry.second.name == name;
    });
  };

  for(int step = 0; step < 3000; ++step) {
    int const action = std::uniform_int_distribution<>(0, 9)(rng);
    // Half the names come from a few shared ones, so that names are shared
    // by several records and their counts go up and down.
    std::string const unique = "n" + std::to_string(counter++);
    std::string const shared = "s" + std::to_string(pick(8));
    auto const name_in = [&](Directory parent) {
      return pick(2) == 0 && !taken(parent, shared) ? shared : unique;
    };
    if(action <= 3 || model.empty()) {
      Directory const parent = dirs[pick(dirs.size())];
      std::string const name = name_in(parent);
      if(action % 2 == 0) {
        Directory d = db.add_directory(parent, props(name, counter));
        dirs.push_back(d);
        model[d] = {.name = name, .parent = parent};
      }
      else {
        File f = db.add_file(parent, props(name, counter));
        model[f] = {.name = name, .parent = parent};
      }
    }
    else if(action <= 5) {
      Record const rec = any_record();
      if(Directory const d = rec.as_directory()) {
        if(!descendants(db, d).empty()) {
          continue;
        }
        db.remove(d);
        std::erase(dirs, d);
      }
      else {
        db.remove(rec.as_file());
      }
      model.erase(rec);
    }
    else if(action == 6) {
      Record const rec = any_record();
      // Sometimes to its own name, or to its own name as a view of itself.
      std::string const name = pick(10) == 0 ? model[rec].name
                                             : name_in(model[rec].parent);
      if(name == model[rec].name && pick(2) == 0) {
        visit(rec, [&](auto h) { db.rename(h, h.name(db)); });
      }
      else {
        visit(rec, [&](auto h) { db.rename(h, name); });
      }
      model[rec].name = name;
    }
    else if(action == 7) {
      Record const rec = any_record();
      Directory const to = dirs[pick(dirs.size())];
      if(taken(to, model[rec].name)) {
        continue;
      }
      if(Directory const d = rec.as_directory()) {
        if(to == d || is_ancestor_of(db, d, to) || to == model[rec].parent) {
          continue;
        }
        db.move(d, to);
      }
      else {
        if(to == model[rec].parent) {
          continue;
        }
        db.move(rec.as_file(), to);
      }
      model[rec].parent = to;
    }
    else if(action == 8) {
      Record rec = any_record();
      visit(rec, [&](auto h) { db.set_size(h, counter % 13); });
    }
    else if(step % 50 == 0) {
      Remap const remap = db.compact();
      std::map<Record, Model> remapped;
      for(auto const& [rec, m] : model) {
        remapped[remap(rec)] = {.name = m.name, .parent = remap(m.parent)};
      }
      model = std::move(remapped);
      for(Directory& d : dirs) {
        d = remap(d);
      }
    }

    // Boost.Test's assertions are slow enough to dominate a check of every
    // record on every step, so they're only used on a mismatch.
    BOOST_TEST_REQUIRE(db.record_count() == model.size());
    for(auto const& [rec, m] : model) {
      if(!rec.exists(db) || rec.name(db) != m.name || rec.parent(db) != m.parent) {
        BOOST_FAIL("step " << step << ": " << rec << " doesn't match the model");
      }
    }
    if(!detail::Access::names_counted(db)) {
      BOOST_FAIL("step " << step << ": the names' counts are wrong");
    }
    if(step % 100 == 0) {
      check_ordinals(db);
    }
  }
  check_ordinals(db);
}

BOOST_AUTO_TEST_SUITE_END()
