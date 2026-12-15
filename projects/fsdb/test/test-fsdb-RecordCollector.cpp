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
#include <boost/filesystem.hpp>
#include <boost/filesystem/fstream.hpp>
#include <boost/test/unit_test.hpp>
#include <boost/thread/executors/basic_thread_pool.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "fsdb/Algorithm.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/RecordCollector.hpp"

#ifndef _WIN32
#  include <sys/stat.h>
#endif

namespace {

struct TempDirFixture {
  boost::filesystem::path temp_dir;

  TempDirFixture() {
    temp_dir = boost::filesystem::temp_directory_path() /
               boost::filesystem::unique_path("fsdb_test_%%%%-%%%%-%%%%");
    boost::filesystem::create_directories(temp_dir);
  }

  ~TempDirFixture() {
    boost::system::error_code ec;
    boost::filesystem::remove_all(temp_dir, ec);
  }
};

// Collects the paths in one bulk add, as scanning several paths does. The
// paths are empty directories, so this adds only them and their ancestors.
void collect(fsdb::Database& db, std::vector<std::string> const& paths) {
  auto adder = db.begin_bulk_add();
  fsdb::RecordCollector collector(adder);
  for(auto&& path : paths) {
    collector.collect_path(path);
  }
  collector.commit();
}

// Wide and deep enough that a parallel scan lists directories on several
// threads at once, with a file of a different size in each directory.
void make_tree(boost::filesystem::path const& root) {
  namespace bfs = boost::filesystem;
  for(int i = 0; i < 16; ++i) {
    for(int j = 0; j < 8; ++j) {
      auto dir = root / ("d" + std::to_string(i)) / ("e" + std::to_string(j));
      bfs::create_directories(dir / "deeper");
      bfs::ofstream(dir / "file.txt") << std::string(i * 8 + j, 'x');
      bfs::ofstream(dir / "deeper" / "leaf.txt") << "leaf";
    }
  }
}

// Every record's path, with the size of each file, sorted so that scans can
// be compared whatever order they added records in.
std::vector<std::pair<std::string, std::uint64_t>> contents(fsdb::Database const& db) {
  std::vector<std::pair<std::string, std::uint64_t>> ret;
  for(fsdb::Record r : db.records()) {
    ret.emplace_back(r.path(db).string(), r.is_file() ? r.size(db) : 0);
  }
  std::ranges::sort(ret);
  return ret;
}

template <typename Executor>
std::vector<std::pair<std::string, std::uint64_t>> collect_with(
    boost::filesystem::path const& root,
    Executor& executor) {
  fsdb::Database db(fsdb::DatabaseCreationInfo().include_file_size(true));
  auto adder = db.begin_bulk_add();
  fsdb::RecordCollector collector(adder);
  collector.collect_path(root.string(), executor);
  collector.commit();
  return contents(db);
}

struct RejectingExecutor {
  void submit(const std::function<void()>&) {
    throw std::runtime_error("rejected");
  }
};

} // namespace

BOOST_AUTO_TEST_SUITE(RecordCollector_Tests)

BOOST_FIXTURE_TEST_CASE(collect_path_adds_ancestors, TempDirFixture) {
  using namespace fsdb;
  auto const leaf = temp_dir / "a" / "b" / "c";
  boost::filesystem::create_directories(leaf);

  Database db;
  collect(db, {leaf.string()});

  Directory const leaf_id = db.find_directory(leaf.string());
  BOOST_REQUIRE(leaf_id != Directory());
  Directory const c_ref = leaf_id;
  BOOST_CHECK_EQUAL(c_ref.name(db), "c");
  Directory const b_ref = c_ref.parent(db);
  BOOST_CHECK_EQUAL(b_ref.name(db), "b");
  Directory const a_ref = b_ref.parent(db);
  BOOST_CHECK_EQUAL(a_ref.name(db), "a");
  // The database's path is in fsdb's format, and leaf's in the platform's,
  // so they're compared as paths.
  BOOST_CHECK(Record(c_ref).path(db) == Path(leaf.string()));

  // The top of the path is a directory of its own below the root sentinel.
  Directory top = a_ref;
  fsdb::for_each_ancestor(db, a_ref, [&](Directory dir) { top = dir; });
#ifndef _WIN32
  BOOST_CHECK_EQUAL(top.name(db), "/");
#endif

  for(Directory dir : db.directories()) {
    BOOST_CHECK(!dir.name(db).empty());
  }
}

BOOST_FIXTURE_TEST_CASE(collect_path_ignores_trailing_separators, TempDirFixture) {
  using namespace fsdb;
  auto const sub_dir = temp_dir / "sub_dir";
  boost::filesystem::create_directories(sub_dir);

  Database once;
  collect(once, {sub_dir.string()});

  Database repeated;
  collect(
      repeated,
      {sub_dir.string() + "/", sub_dir.string(), sub_dir.string() + "///"});

  BOOST_CHECK_EQUAL(repeated.directory_count(), once.directory_count());
  BOOST_CHECK(repeated.find_directory(sub_dir.string()) != Directory());
  for(Directory dir : repeated.directories()) {
    BOOST_CHECK(!dir.name(repeated).empty());
  }
}

BOOST_FIXTURE_TEST_CASE(collect_path_reuses_ancestors, TempDirFixture) {
  using namespace fsdb;
  auto const sibling1 = temp_dir / "parent" / "sibling1";
  auto const sibling2 = temp_dir / "parent" / "sibling2";
  boost::filesystem::create_directories(sibling1);
  boost::filesystem::create_directories(sibling2);

  Database one;
  collect(one, {sibling1.string()});

  // Within one bulk add, and in a later one.
  Database both;
  collect(both, {sibling1.string(), sibling2.string()});
  Database later;
  collect(later, {sibling1.string()});
  collect(later, {sibling2.string()});

  for(Database const* db : {&both, &later}) {
    BOOST_CHECK_EQUAL(db->directory_count(), one.directory_count() + 1);
    Directory s1 = db->find_directory(sibling1.string());
    Directory s2 = db->find_directory(sibling2.string());
    BOOST_REQUIRE(s1 != Directory());
    BOOST_REQUIRE(s2 != Directory());
    BOOST_CHECK_EQUAL(s1.parent(*db), s2.parent(*db));
  }
}

BOOST_FIXTURE_TEST_CASE(collect_path_tells_apart_names_in_different_branches, TempDirFixture) {
  using namespace fsdb;
  auto const dir_a = temp_dir / "branch_a" / "target";
  auto const dir_b = temp_dir / "branch_b" / "target";
  boost::filesystem::create_directories(dir_a);
  boost::filesystem::create_directories(dir_b);

  Database db;
  collect(db, {dir_a.string()});
  auto const after_a = db.directory_count();
  BOOST_CHECK(db.find_directory(dir_b.string()) == Directory());

  // branch_b and its target are new; seeing dir_a again adds nothing.
  collect(db, {dir_b.string(), dir_a.string()});
  BOOST_CHECK_EQUAL(db.directory_count(), after_a + 2);

  Directory const a = db.find_directory(dir_a.string());
  Directory const b = db.find_directory(dir_b.string());
  BOOST_REQUIRE(a != Directory());
  BOOST_REQUIRE(b != Directory());
  BOOST_CHECK(a != b);
  BOOST_CHECK(
      db.find_directory((temp_dir / "branch_a" / "unknown").string()) ==
      Directory());
}

BOOST_FIXTURE_TEST_CASE(collects_agrees_with_what_a_scan_adds, TempDirFixture) {
  using namespace fsdb;
  namespace bfs = boost::filesystem;
  auto const root = temp_dir / "root";
  bfs::create_directories(root / "dir" / "nested");
  {
    bfs::ofstream(root / "file.txt") << "a";
  }
  {
    bfs::ofstream(root / "dir" / "nested" / "deep.txt") << "b";
  }
  {
    bfs::ofstream(root / ".hidden") << "c";
  }
#ifndef _WIN32
  bfs::create_symlink(root / "file.txt", root / "link_to_file");
  bfs::create_directory_symlink(root / "dir", root / "link_to_dir");
  BOOST_REQUIRE_EQUAL(::mkfifo((root / "dir" / "fifo").c_str(), 0600), 0);
#endif

  Database db(DatabaseCreationInfo().include_file_size(true));
  collect(db, {root.string()});

  std::size_t checked = 0;
  for(bfs::recursive_directory_iterator i(root), end; i != end; ++i) {
    auto const path = i->path().string();
    bool const added = db.find_file(path) != File() ||
                       db.find_directory(path) != Directory();
    BOOST_TEST_INFO(path);
    BOOST_CHECK_EQUAL(RecordCollector::collects(root.string(), path), added);
    ++checked;
  }
  BOOST_CHECK_GE(checked, 5u);

  // Through a symbolic link to a directory, and outside the root.
  BOOST_CHECK(!RecordCollector::collects(
      root.string(),
      (root / "link_to_dir" / "nested").string()));
  BOOST_CHECK(!RecordCollector::collects(root.string(), temp_dir.string()));
  BOOST_CHECK(!RecordCollector::collects(
      root.string(),
      (temp_dir / "rootless" / "x").string()));
  BOOST_CHECK(RecordCollector::collects(root.string(), root.string()));
}

// Excluded directories are left out with everything in them, wherever they
// are below the root.
BOOST_FIXTURE_TEST_CASE(collect_path_leaves_out_excluded_directories, TempDirFixture) {
  using namespace fsdb;
  namespace bfs = boost::filesystem;
  auto const root = temp_dir / "root";
  bfs::create_directories(root / "skip" / "inner");
  bfs::create_directories(root / "keep" / "skip_not" / "deep");
  bfs::create_directories(root / "keep" / "nested_skip" / "inner");
  bfs::create_directories(temp_dir / "elsewhere");
  bfs::ofstream(root / "skip" / "inner" / "a.txt") << "a";
  bfs::ofstream(root / "keep" / "b.txt") << "b";
  bfs::ofstream(root / "keep" / "nested_skip" / "inner" / "c.txt") << "c";
  bfs::ofstream(root / "keep" / "skip_not" / "deep" / "d.txt") << "d";
  // Named like an excluded directory, but somewhere else.
  bfs::create_directories(root / "keep" / "skip");
  bfs::ofstream(root / "keep" / "skip" / "e.txt") << "e";

  auto scan = [&](std::vector<Path> const& excluded) {
    Database db(DatabaseCreationInfo().include_file_size(true));
    auto adder = db.begin_bulk_add();
    RecordCollector collector(adder);
    collector.collect_path(root.string(), std::span<Path const>(excluded));
    collector.commit();
    return contents(db);
  };
  // Compared as fsdb paths, as on Windows the records' paths are separated by
  // slashes and the ones built here by backslashes.
  auto has = [](auto const& records, bfs::path const& path) {
    return std::ranges::any_of(records, [&](auto const& r) {
      return Path(r.first) == Path(path.string());
    });
  };

  auto const all = scan({});
  BOOST_CHECK(has(all, root / "skip" / "inner" / "a.txt"));

  // Below the root, with a trailing separator, two levels down, and not
  // below the root at all.
  auto const excluded = scan({
      Path((root / "skip").string()),
      Path((root / "keep" / "nested_skip").string() + "/"),
      Path((temp_dir / "elsewhere").string()),
      Path(root.string()),
  });
  BOOST_CHECK(!has(excluded, root / "skip"));
  BOOST_CHECK(!has(excluded, root / "skip" / "inner"));
  BOOST_CHECK(!has(excluded, root / "skip" / "inner" / "a.txt"));
  BOOST_CHECK(!has(excluded, root / "keep" / "nested_skip"));
  BOOST_CHECK(!has(excluded, root / "keep" / "nested_skip" / "inner" / "c.txt"));
  BOOST_CHECK(has(excluded, root / "keep"));
  BOOST_CHECK(has(excluded, root / "keep" / "b.txt"));
  // A name that merely starts like an excluded one is still collected.
  BOOST_CHECK(has(excluded, root / "keep" / "skip_not" / "deep" / "d.txt"));
  // So is one with an excluded directory's name in another directory.
  BOOST_CHECK(has(excluded, root / "keep" / "skip" / "e.txt"));
  BOOST_CHECK_EQUAL(excluded.size(), all.size() - 6);

  // The root itself is never excluded.
  BOOST_CHECK(has(scan({Path(root.string())}), root / "keep" / "b.txt"));
  BOOST_CHECK(scan({Path(root.string())}) == all);
}

BOOST_FIXTURE_TEST_CASE(collects_agrees_with_exclusions, TempDirFixture) {
  using namespace fsdb;
  namespace bfs = boost::filesystem;
  auto const root = temp_dir / "root";
  bfs::create_directories(root / "dir" / "excluded" / "nested");
  bfs::create_directories(root / "dir" / "excluded_not");
  bfs::ofstream(root / "dir" / "file.txt") << "a";
  bfs::ofstream(root / "dir" / "excluded" / "nested" / "deep.txt") << "b";
  bfs::ofstream(root / "dir" / "excluded_not" / "ok.txt") << "c";

  std::vector<Path> const excluded{Path((root / "dir" / "excluded").string() + "/")};
  Database db(DatabaseCreationInfo().include_file_size(true));
  {
    auto adder = db.begin_bulk_add();
    RecordCollector collector(adder);
    collector.collect_path(root.string(), std::span<Path const>(excluded));
    collector.commit();
  }

  std::size_t checked = 0;
  for(bfs::recursive_directory_iterator i(root), end; i != end; ++i) {
    auto const path = i->path().string();
    bool const added = db.find_file(path) != File() ||
                       db.find_directory(path) != Directory();
    BOOST_TEST_INFO(path);
    BOOST_CHECK_EQUAL(RecordCollector::collects(root.string(), path, excluded), added);
    ++checked;
  }
  BOOST_CHECK_EQUAL(checked, 7u);
  BOOST_CHECK(!RecordCollector::collects(
      root.string(),
      (root / "dir" / "excluded").string(),
      excluded));
  BOOST_CHECK(
      RecordCollector::collects(root.string(), (root / "dir" / "excluded").string()));
  BOOST_CHECK(RecordCollector::collects(root.string(), root.string(), excluded));
}

BOOST_FIXTURE_TEST_CASE(
    collect_path_with_executor_and_exclusions_matches_inline,
    TempDirFixture) {
  using namespace fsdb;
  auto const root = temp_dir / "root";
  make_tree(root);
  std::vector<Path> const excluded{
      Path((root / "d3").string()),
      Path((root / "d7" / "e2").string())};

  auto scan = [&](auto&&... executor) {
    Database db(DatabaseCreationInfo().include_file_size(true));
    auto adder = db.begin_bulk_add();
    RecordCollector collector(adder);
    collector.collect_path(root.string(), std::span<Path const>(excluded), executor...);
    collector.commit();
    return contents(db);
  };
  auto const expected = scan();
  Database db(DatabaseCreationInfo().include_file_size(true));
  collect(db, {root.string()});
  BOOST_REQUIRE_LT(expected.size(), contents(db).size());

  boost::executors::basic_thread_pool pool(4);
  BOOST_CHECK(scan(pool) == expected);
  RejectingExecutor rejecting;
  BOOST_CHECK(scan(rejecting) == expected);
}

#ifdef __APPLE__
// The Data volume is collected once, through firmlinks such as /Users, which
// are the paths FSEvents reports. Its mount point and other volumes mounted
// below / are left to scans of their own.
BOOST_AUTO_TEST_CASE(collects_each_volume_once_from_root) {
  using fsdb::RecordCollector;
  BOOST_CHECK(RecordCollector::collects("/", "/Users"));
  BOOST_CHECK(RecordCollector::collects("/", "/private/tmp"));
  BOOST_CHECK(!RecordCollector::collects("/", "/System/Volumes/Data"));
  BOOST_CHECK(!RecordCollector::collects("/", "/System/Volumes/Data/Users"));
  BOOST_CHECK(!RecordCollector::collects("/", "/dev"));
}
#endif

BOOST_FIXTURE_TEST_CASE(collect_path_reports_progress_per_directories, TempDirFixture) {
  using namespace fsdb;
  namespace bfs = boost::filesystem;
  constexpr auto kPer = RecordCollector::kDirectoriesPerProgress;
  auto const root = temp_dir / "root";
  // Enough for two reports, with some over that aren't reported.
  for(std::uint32_t i = 0; i < 2 * kPer + kPer / 2; ++i) {
    bfs::create_directories(root / "outer" / std::to_string(i));
  }

  Database db;
  auto adder = db.begin_bulk_add();
  RecordCollector collector(adder);
  std::vector<std::size_t> counts;
  collector.on_progress([&] { counts.push_back(db.directory_count()); });
  collector.collect_path(root.string());
  collector.commit();

  // The root and its ancestors are added before the scan and aren't counted.
  std::size_t const before_scan = db.directory_count() - (2 * kPer + kPer / 2 + 1);
  BOOST_REQUIRE_EQUAL(counts.size(), 2u);
  BOOST_CHECK_EQUAL(counts[0], before_scan + kPer);
  BOOST_CHECK_EQUAL(counts[1], before_scan + (std::size_t{2} * kPer));
}

BOOST_FIXTURE_TEST_CASE(record_collector_abort_reverts_directories, TempDirFixture) {
  using namespace fsdb;
  auto const empty_sub = temp_dir / "empty_sub";
  boost::filesystem::create_directories(empty_sub);

  Database db;
  {
    auto adder = db.begin_bulk_add();
    RecordCollector collector(adder);
    collector.collect_path(empty_sub.string());
    BOOST_CHECK(db.directory_count() > 0);
    // Abort should truncate newly collected records.
    collector.abort();
  }
  BOOST_CHECK_EQUAL(db.directory_count(), 0);
}

BOOST_FIXTURE_TEST_CASE(collect_path_with_executor_matches_inline, TempDirFixture) {
  using namespace fsdb;
  auto const root = temp_dir / "root";
  make_tree(root);

  Database db(DatabaseCreationInfo().include_file_size(true));
  collect(db, {root.string()});
  auto const expected = contents(db);
  BOOST_REQUIRE_GT(expected.size(), 16u * 8u * 4u);

  boost::executors::basic_thread_pool pool(4);
  auto const pooled = collect_with(root, pool);
  BOOST_CHECK(pooled == expected);

  // The calling thread lists everything itself.
  RejectingExecutor rejecting;
  auto const rejected = collect_with(root, rejecting);
  BOOST_CHECK(rejected == expected);
}

// The daemon shares one pool between requests, so a scan can run on one of
// the pool's own threads. With one thread, nothing else can run the scan's
// tasks, so the scan has to finish them itself.
BOOST_FIXTURE_TEST_CASE(collect_path_from_inside_its_executor, TempDirFixture) {
  using namespace fsdb;
  auto root = temp_dir / "root";
  make_tree(root);

  Database db(DatabaseCreationInfo().include_file_size(true));
  collect(db, {root.string()});
  auto const expected = contents(db);

  boost::executors::basic_thread_pool pool(1);
  std::promise<std::vector<std::pair<std::string, std::uint64_t>>> result;
  auto done = result.get_future();
  pool.submit([&] {
    try {
      result.set_value(collect_with(root, pool));
    }
    catch(...) {
      result.set_exception(std::current_exception());
    }
  });
  BOOST_REQUIRE(
      done.wait_for(std::chrono::seconds(60)) == std::future_status::ready);
  BOOST_CHECK(done.get() == expected);
}

BOOST_AUTO_TEST_SUITE_END()
