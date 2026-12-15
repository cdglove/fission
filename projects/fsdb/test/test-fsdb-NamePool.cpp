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
#include <boost/test/unit_test.hpp>

#include <array>
#include <sstream>
#include <string>
#include <vector>

#include "Access.hpp"
#include "fsdb/Algorithm.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/detail/NamePool.hpp"

namespace {
using fsdb::detail::NameId;
using fsdb::detail::NamePool;

fsdb::RecordProperties props(std::string const& name) {
  return fsdb::RecordProperties(name);
}
} // namespace

BOOST_AUTO_TEST_CASE(NamePool_empty_name_is_id_zero) {
  NamePool pool;
  BOOST_TEST(pool.intern("") == NamePool::kEmpty);
  BOOST_TEST(pool.name(NamePool::kEmpty).empty());
  pool.release(NamePool::kEmpty);
  BOOST_TEST(pool.find("") == NamePool::kEmpty);
}

BOOST_AUTO_TEST_CASE(NamePool_keeps_each_name_once) {
  NamePool pool;
  NameId const a = pool.intern("readme");
  NameId const b = pool.intern("Makefile");
  BOOST_TEST(pool.intern("readme") == a);
  BOOST_TEST(a != b);
  BOOST_TEST(pool.count(a) == 2u);
  BOOST_TEST(pool.count(b) == 1u);
  BOOST_TEST(pool.name(a) == "readme");
  // Case matters: these are different names.
  BOOST_TEST(pool.intern("README") != a);
  BOOST_TEST(pool.size() == 3u);
  // The empty name, then each name with its header, rounded up to a unit.
  BOOST_TEST(pool.byte_count() == 8u + (8 + 8) + (8 + 8) + (8 + 8));
}

BOOST_AUTO_TEST_CASE(NamePool_last_release_kills_the_name) {
  NamePool pool;
  NameId const a = pool.intern("a.txt");
  pool.intern("a.txt");
  pool.release(a);
  BOOST_TEST(pool.find("a.txt") == a);
  pool.release(a);
  BOOST_TEST(pool.count(a) == 0u);
  BOOST_TEST(pool.find("a.txt") == NamePool::kNoRoom);
  BOOST_TEST(pool.size() == 0u);
  BOOST_TEST(pool.dead_bytes() == 16u);
  // A dead name stays readable until compacting, and comes back as a new
  // name.
  BOOST_TEST(pool.name(a) == "a.txt");
  NameId const again = pool.intern("a.txt");
  BOOST_TEST(again != a);
  BOOST_TEST(pool.name(again) == "a.txt");
}

// Names don't move as the pool grows, so views of them stay valid, and a
// view of the pool's own name can be interned.
BOOST_AUTO_TEST_CASE(NamePool_views_stay_valid_while_adding) {
  NamePool pool;
  NameId const first = pool.intern("first");
  auto const view = pool.name(first);
  for(int i = 0; i < 200'000; ++i) {
    pool.intern("name" + std::to_string(i));
  }
  BOOST_TEST(view.data() == pool.name(first).data());
  BOOST_TEST(view == "first");
  BOOST_TEST(pool.intern(pool.name(first)) == first);
  BOOST_TEST(pool.count(first) == 2u);
}

BOOST_AUTO_TEST_CASE(NamePool_compact_maps_ids) {
  NamePool pool;
  std::vector<NameId> ids;
  ids.reserve(1000);
  for(int i = 0; i < 1000; ++i) {
    ids.push_back(pool.intern("name" + std::to_string(i)));
  }
  for(int i = 0; i < 1000; i += 2) {
    pool.release(ids[i]);
  }
  std::size_t const live = pool.byte_count() - pool.dead_bytes();
  std::vector<NameId> const to = pool.compact();
  BOOST_TEST(pool.dead_bytes() == 0u);
  BOOST_TEST(pool.byte_count() == live);
  BOOST_TEST(pool.size() == 500u);
  for(int i = 0; i < 1000; ++i) {
    std::string const name = "name" + std::to_string(i);
    if(i % 2 == 0) {
      BOOST_TEST(to[ids[i]] == NamePool::kEmpty);
      BOOST_TEST(pool.find(name) == NamePool::kNoRoom);
    }
    else {
      BOOST_TEST(pool.name(to[ids[i]]) == name);
      BOOST_TEST(pool.find(name) == to[ids[i]]);
      BOOST_TEST(pool.count(to[ids[i]]) == 1u);
    }
  }
  NameId const added = pool.intern("new");
  BOOST_TEST(pool.name(added) == "new");
}

BOOST_AUTO_TEST_CASE(NamePool_reports_no_room) {
  // Room for the smallest reservation, less the empty name and two headers.
  // That's a page on most systems, but 64 KB on Windows.
  NamePool pool(1);
  std::size_t const room = daily::VirtualMemory(1).size();
  std::string const half(room / 2 - 16, 'x');
  BOOST_TEST(pool.intern(half) != NamePool::kNoRoom);
  BOOST_TEST(pool.intern(std::string(room / 2 - 16, 'y')) != NamePool::kNoRoom);
  BOOST_TEST(pool.intern(std::string(17, 'z')) == NamePool::kNoRoom);
  // A name already there needs no room.
  BOOST_TEST(pool.intern(half) != NamePool::kNoRoom);

  NamePool big;
  BOOST_TEST(
      big.intern(std::string(NamePool::kMaxLength + 1, 'x')) == NamePool::kNoRoom);
  BOOST_TEST(
      big.intern(std::string(NamePool::kMaxLength, 'x')) != NamePool::kNoRoom);
}

// Files and directories share one pool, and renames count names up and
// down.
BOOST_AUTO_TEST_CASE(Database_shares_and_counts_names) {
  using namespace fsdb;
  Database db{DatabaseCreationInfo()};
  Directory a = db.add_directory(db.root(), props("a"));
  Directory const b = db.add_directory(db.root(), props("b"));
  Directory const headers = db.add_directory(a, props("Headers"));
  File file = db.add_file(b, props("Headers"));
  auto const& names = detail::Access::names(db);
  NameId const id = names.find("Headers");
  BOOST_TEST(names.count(id) == 2u);
  BOOST_TEST(detail::Access::names_counted(db));

  // To its own name, and to a view of it.
  BOOST_TEST(db.rename(headers, "Headers"));
  BOOST_TEST(db.rename(file, file.name(db)));
  BOOST_TEST(names.count(id) == 2u);

  BOOST_TEST(db.rename(file, "Modules"));
  BOOST_TEST(names.count(id) == 1u);
  BOOST_TEST(file.name(db) == "Modules");
  db.remove(headers);
  BOOST_TEST(names.find("Headers") == NamePool::kNoRoom);
  BOOST_TEST(detail::Access::names_counted(db));
  BOOST_TEST(db.find_file("b/Modules") == file);
  // A component that's no record's name, and a path whose components are
  // all names but which isn't anything's path.
  BOOST_TEST(!db.find_file("b/Nothing"));
  BOOST_TEST(!db.find_record("a/Modules"));
  BOOST_TEST(!db.find_record("Modules"));
  BOOST_TEST(db.find_directory("a") == a);
}

BOOST_AUTO_TEST_CASE(Database_names_survive_saving_and_compacting) {
  using namespace fsdb;
  Database db{DatabaseCreationInfo().track_name_ordinal(true)};
  std::vector<File> files;
  for(int i = 0; i < 100; ++i) {
    Directory d = db.add_directory(db.root(), props("d" + std::to_string(i)));
    files.push_back(
        db.add_file(d, props(i % 3 == 0 ? "shared" : "f" + std::to_string(i))));
  }
  // Dead names and free slots both go in the file.
  for(int i = 0; i < 100; i += 4) {
    db.remove(files[i]);
  }

  std::stringstream stream;
  {
    boost::archive::binary_oarchive out(stream);
    out << db;
  }
  Database loaded;
  {
    boost::archive::binary_iarchive in(stream);
    in >> loaded;
  }
  BOOST_TEST(detail::Access::names_counted(loaded));
  for(int i = 0; i < 100; ++i) {
    if(i % 4 != 0) {
      std::string const name = i % 3 == 0 ? "shared" : "f" + std::to_string(i);
      BOOST_TEST(files[i].name(loaded) == name);
    }
  }

  Remap const remap = loaded.compact();
  BOOST_TEST(detail::Access::names(loaded).dead_bytes() == 0u);
  BOOST_TEST(detail::Access::names_counted(loaded));
  for(int i = 0; i < 100; ++i) {
    if(i % 4 != 0) {
      std::string const name = i % 3 == 0 ? "shared" : "f" + std::to_string(i);
      BOOST_TEST(remap(files[i]).name(loaded) == name);
    }
  }
}

namespace {
// Matches record by record, hiding matches_name, so that the searches don't
// go by name.
template <typename Match>
struct ByRecord {
  Match match;
  std::size_t size() const {
    return match.size();
  }
  template <typename Handle>
  bool operator()(fsdb::Database const& db, Handle h) const {
    return match(db, h);
  }
  template <typename Handle>
  bool operator()(std::size_t term, fsdb::Database const& db, Handle h) const {
    return match(term, db, h);
  }
};
} // namespace

// Matching each distinct name once finds what matching each record finds.
BOOST_AUTO_TEST_CASE(searches_by_name_match_searches_by_record) {
  using namespace fsdb;
  Database db{DatabaseCreationInfo()};
  std::vector<Directory> dirs{db.root()};
  std::array const names = {
      "Headers",
      "Info.plist",
      "README.md",
      "readme.txt",
      "src",
      "test",
      "a.h",
      "b.cpp"};
  for(int i = 0; i < 400; ++i) {
    Directory const parent = dirs[(static_cast<std::size_t>(i) * 7) % dirs.size()];
    std::string const name = std::string(names[i % 8]) +
                             (i % 3 == 0 ? "" : std::to_string(i / 8));
    if(db.find_record(
           parent.path(db).string_view().empty()
               ? name
               : std::string(parent.path(db).string_view()) + "/" + name)) {
      continue;
    }
    if(i % 4 == 0) {
      dirs.push_back(db.add_directory(parent, props(name)));
    }
    else {
      db.add_file(parent, props(name));
    }
  }
  BOOST_TEST(db.name_count() < db.record_count());

  auto const files_by_name = [&](auto const& match) {
    std::vector<File> found;
    find_files(db, match, std::back_inserter(found));
    return found;
  };
  for(char const* term : {"Head", "readme", "README", ".h", "zz", "1"}) {
    BOOST_TEST(
        files_by_name(MatchName(term)) ==
        files_by_name(ByRecord<MatchName>{MatchName(term)}));
    BOOST_TEST(
        files_by_name(MatchNameNoCase(term)) ==
        files_by_name(ByRecord<MatchNameNoCase>{MatchNameNoCase(term)}));
  }

  std::vector<std::vector<std::string>> const term_lists{
      {"src", ".h"},
      {"Headers", "readme"},
      {"test"}};
  for(auto const& terms : term_lists) {
    std::vector<Record> by_name;
    std::vector<Record> by_record;
    find_paths(db, MatchAll<MatchNameNoCase>(terms), std::back_inserter(by_name));
    find_paths(
        db,
        ByRecord<MatchAll<MatchNameNoCase>>{MatchAll<MatchNameNoCase>(terms)},
        std::back_inserter(by_record));
    BOOST_TEST(by_name == by_record);
  }

  // A range smaller than the names is searched record by record.
  std::vector<Record> few;
  for(Record r : db.records()) {
    if(few.size() < 10) {
      few.push_back(r);
    }
  }
  std::vector<Record> in_few;
  std::vector<Record> in_few_by_record;
  find_records(db, few, MatchNameNoCase("e"), std::back_inserter(in_few));
  find_records(
      db,
      few,
      ByRecord<MatchNameNoCase>{MatchNameNoCase("e")},
      std::back_inserter(in_few_by_record));
  BOOST_TEST(in_few == in_few_by_record);
}

// A record whose name id is inside a name, rather than at its start, would
// read its length from another name's characters, so loading rejects it.
BOOST_AUTO_TEST_CASE(Database_load_rejects_ids_inside_names) {
  using namespace fsdb;
  Database db{DatabaseCreationInfo()};
  // Names of up to 8 characters take two units, so these have ids 1, 3, ...,
  // 19, and the long name starts at 21 and takes several units.
  for(int i = 0; i < 10; ++i) {
    db.add_file(db.root(), props("f" + std::to_string(i)));
  }
  File const long_name = db.add_file(db.root(), props("a-name-of-more-than-one-unit"));
  BOOST_TEST_REQUIRE(detail::Access::row(db, long_name).name == 21u);

  std::stringstream stream;
  {
    boost::archive::binary_oarchive out(stream);
    out << db;
  }
  std::string bytes = stream.str();
  // The long name's row is written as its parent, the root's slot, then its
  // name's id. Move the id one unit into the name.
  std::string const row("\x01\x00\x00\x00\x15\x00\x00\x00", 8);
  std::size_t const at = bytes.find(row, bytes.find("a-name-of-more-than-one-unit"));
  BOOST_TEST_REQUIRE(at != std::string::npos);
  bytes[at + 4] = '\x16';

  std::stringstream corrupt(bytes);
  Database loaded;
  boost::archive::binary_iarchive in(corrupt);
  BOOST_CHECK_THROW(in >> loaded, std::runtime_error);
}
