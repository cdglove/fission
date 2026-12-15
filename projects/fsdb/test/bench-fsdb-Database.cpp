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
#include <benchmark/benchmark.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "fsdb/Algorithm.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordMatch.hpp"
#include "fsdb/View.hpp"

#include "DatabaseGenerator.hpp"

namespace {

constexpr int kMinRecords = 128;

// Set to 1, for example with -DFSDB_BENCH_LONG_TESTS=1, to include larger
// sizes, such as databases of 10 million records.
#ifndef FSDB_BENCH_LONG_TESTS
#  define FSDB_BENCH_LONG_TESTS 0
#endif
#if FSDB_BENCH_LONG_TESTS
constexpr int kMaxRecords = 1024 * 1024;
constexpr int kMaxPathDepth = 1024;
#else
constexpr int kMaxRecords = 1024;
constexpr int kMaxPathDepth = 32;
#endif

void build_db_recursive(
    fsdb::BulkRecordAdder& adder,
    fsdb::Directory parent,
    std::string& name,
    int width,
    int depth,
    int current_depth) {
  if(current_depth == depth) {
    name.push_back('f');
    name.push_back('0');
    for(int i = 0; i < width; ++i) {
      adder.add_file_unordered(
          parent,
          fsdb::RecordProperties(name).modified(10000 + i));
      ++name.back();
    }
    name.pop_back();
    name.pop_back();
    return;
  }

  for(int i = 0; i < width; ++i) {
    fsdb::Directory new_dir = adder.add_directory_unordered(
        parent,
        fsdb::RecordProperties(name).modified(10000 + i));
    build_db_recursive(adder, new_dir, name, width, depth, current_depth + 1);
    ++name[current_depth];
  }
  name[current_depth] = current_depth % 2 ? 'A' : 'a';
}

void build_db_by_depth(fsdb::Database& db, int width, int depth, int min_name_length) {
  std::string name;
  auto const name_length = std::max(min_name_length, depth);
  for(int i = 0; i < name_length; ++i) {
    name.push_back('0');
  }

  auto const root = db.add_directory(
      db.root(),
      fsdb::RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));
  auto adder = db.begin_bulk_add();
  adder.skip_resolve(true);
  build_db_recursive(adder, root, name, width, depth, 0);
}

void build_db_by_file_count(fsdb::Database& db, std::int64_t num_files, int min_name_length) {
  int depth = static_cast<int>(std::log2(num_files)) - 1;
  build_db_by_depth(db, 2, depth, min_name_length);
}

void fsdb_build_database(benchmark::State& state) {
  for(auto _ : state) {
    fsdb::Database db;
    build_db_by_file_count(db, state.range(0), 10);
  }
}
BENCHMARK(fsdb_build_database)->RangeMultiplier(4)->Range(kMinRecords, kMaxRecords);

void fsdb_generate_name_ordinal(benchmark::State& state) {
  fsdb::Database db;
  build_db_by_file_count(db, state.range(0), 10);
  for(auto _ : state) {
    db.generate_ordinal(fsdb::RecordAttribute::Name);
  }
}
BENCHMARK(fsdb_generate_name_ordinal)->RangeMultiplier(4)->Range(kMinRecords, kMaxRecords);

void fsdb_generate_path_ordinal(benchmark::State& state) {
  fsdb::Database db;
  build_db_by_file_count(db, state.range(0), 10);
  for(auto _ : state) {
    db.generate_ordinal(fsdb::RecordAttribute::Path);
  }
}
BENCHMARK(fsdb_generate_path_ordinal)->RangeMultiplier(4)->Range(kMinRecords, kMaxRecords);

void fsdb_generate_modified_ordinal(benchmark::State& state) {
  fsdb::DatabaseCreationInfo info;
  // Flipping on and off again ensures we're tracking the data necessary for the
  // ordinal, but not the ordinal itself.
  info.track_modified_ordinal(true).track_modified_ordinal(false);
  fsdb::Database db(info);
  build_db_by_file_count(db, state.range(0), 10);
  std::mt19937 rng(1);
  std::uniform_int_distribution<std::time_t> random_time(0, 2'000'000'000);
  for(auto&& file : db.files()) {
    db.set_modified(file, random_time(rng));
  }

  for(auto&& dir : db.directories()) {
    db.set_modified(dir, random_time(rng));
  }

  for(auto _ : state) {
    db.generate_ordinal(fsdb::RecordAttribute::ModifiedDate);
  }
}
BENCHMARK(fsdb_generate_modified_ordinal)->RangeMultiplier(4)->Range(kMinRecords, kMaxRecords);

void fsdb_find_file(benchmark::State& state) {
  fsdb::Database db;
  build_db_by_file_count(db, state.range(0), 10);
  std::vector<fsdb::File> found;
  for(auto _ : state) {
    find_files(db, fsdb::MatchName("null"), std::back_inserter(found));
  }
}
BENCHMARK(fsdb_find_file)->RangeMultiplier(4)->Range(kMinRecords, kMaxRecords);

void fsdb_find_directory(benchmark::State& state) {
  fsdb::Database db;
  build_db_by_file_count(db, state.range(0), 10);
  std::vector<fsdb::Directory> found;
  for(auto _ : state) {
    find_directories(db, fsdb::MatchName("null"), std::back_inserter(found));
  }
}
BENCHMARK(fsdb_find_directory)->RangeMultiplier(4)->Range(kMinRecords, kMaxRecords);

void fsdb_find_paths(benchmark::State& state) {
  fsdb::Database db;
  build_db_by_file_count(db, state.range(0), 10);
  std::vector<fsdb::Record> recs;
  fsdb::MatchAll<fsdb::MatchName> find({"null1", "null2"});
  for(auto _ : state) {
    find_paths(db, find, std::back_inserter(recs));
  }
}
BENCHMARK(fsdb_find_paths)->RangeMultiplier(4)->Range(kMinRecords, kMaxRecords);

void fsdb_find_paths_no_case(benchmark::State& state) {
  fsdb::Database db;
  build_db_by_file_count(db, state.range(0), 10);
  std::vector<fsdb::Record> recs;
  fsdb::MatchAll<fsdb::MatchNameNoCase> find({"null1", "null2"});
  for(auto _ : state) {
    find_paths(db, find, std::back_inserter(recs));
  }
}
BENCHMARK(fsdb_find_paths_no_case)->RangeMultiplier(4)->Range(kMinRecords, kMaxRecords);

void fsdb_construct_path_depth(benchmark::State& state) {
  fsdb::Database db;
  int const depth = static_cast<int>(state.range(0));
  build_db_by_depth(db, 1, depth, 10);
  auto f = db.files().begin();
  for(auto _ : state) {
    auto p = (*f).path(db);
    benchmark::DoNotOptimize(p);
  }
}
BENCHMARK(fsdb_construct_path_depth)->RangeMultiplier(2)->Range(2, kMaxPathDepth);

void fsdb_construct_path_count(benchmark::State& state) {
  fsdb::Database db;
  build_db_by_file_count(db, state.range(0), 10);
  auto const b = db.files().begin();
  auto const e = db.files().end();
  auto const f = b;
  for(auto _ : state) {
    for(auto&& f : db.files()) {
      auto p = f.path(db);
      benchmark::DoNotOptimize(p);
    }
  }
}
BENCHMARK(fsdb_construct_path_count)->RangeMultiplier(4)->Range(kMinRecords, kMaxRecords);

class BigDatabaseFixture : public benchmark::Fixture {
 public:
  void SetUp(const ::benchmark::State& /*state*/) override {
    DatabaseGenerator builder;
    db = builder.build_recursive_with_ordinals(5, kLevels);
  }

  void TearDown(const ::benchmark::State& state) override {
  }

  fsdb::Database db;
  int const kLevels = 7;
};

// Moves the same directory back and forth between two parents. Repeatedly
// moving the same records is cheaper than a realistic workload because the
// path ordinal ends up with the moved records already separated from their
// neighbours. See fsdb_move_directory for a realistic workload.
BENCHMARK_DEFINE_F(BigDatabaseFixture, fsdb_move_directory_ping_pong)
(benchmark::State& state) {
  auto root_id = db.root();
  auto const top = fsdb::children(db, root_id);
  std::vector<fsdb::Record> found(top.begin(), top.end());

  // Drill down until we get a small bunch if files to move.
  for(int i = 0; i < kLevels - state.range(0); ++i) {
    auto root = found.front();
    root_id = root.as_directory();
    auto children = fsdb::children(db, root_id);
    found.assign(children.begin(), children.end());
  }

  BOOST_ASSERT(found.size() >= 3);

  for(auto _ : state) {
    db.move(found[1].as_directory(), found[2].as_directory());
    db.move(found[1].as_directory(), root_id);
  }
}

BENCHMARK_REGISTER_F(BigDatabaseFixture, fsdb_move_directory_ping_pong)
    ->Arg(3)
    ->Arg(4)
    ->Arg(5)
    ->Arg(6);

namespace {

// Depth below the database root, where the top level directory is 1.
int directory_depth(fsdb::Database const& db, fsdb::Directory id) {
  return static_cast<int>(fsdb::depth(db, id)) + 1;
}

bool is_self_or_ancestor_of(
    fsdb::Database const& db,
    fsdb::Directory ancestor,
    fsdb::Directory id) {
  return id == ancestor || fsdb::is_ancestor_of(db, ancestor, id);
}

} // namespace

// Moves a random directory to a random new parent each iteration. The
// argument selects the depth of the moved directories, and so the size of
// what is moved, to match fsdb_move_directory_ping_pong.
BENCHMARK_DEFINE_F(BigDatabaseFixture, fsdb_move_directory)
(benchmark::State& state) {
  int const depth = kLevels - static_cast<int>(state.range(0)) + 1;
  std::vector<fsdb::Directory> movable;
  std::vector<fsdb::Directory> parents = {db.root()};
  for(fsdb::Directory const dir : db.directories()) {
    auto const id = dir;
    if(id == db.root()) {
      continue;
    }
    parents.push_back(id);
    if(directory_depth(db, id) == depth) {
      movable.push_back(id);
    }
  }
  BOOST_ASSERT(!movable.empty());

  std::mt19937_64 rng(5);
  for(auto const _ : state) {
    auto const dir = movable[rng() % movable.size()];
    auto const current_parent = dir.parent(db);
    fsdb::Directory new_parent;
    // A directory can't be moved into itself or its descendants.
    do {
      new_parent = parents[rng() % parents.size()];
    } while(new_parent == current_parent ||
            is_self_or_ancestor_of(db, dir, new_parent));
    db.move(dir, new_parent);
  }
}

BENCHMARK_REGISTER_F(BigDatabaseFixture, fsdb_move_directory)
    ->Arg(3)
    ->Arg(4)
    ->Arg(5)
    ->Arg(6);

class UniqueNameGenerator {
 public:
  UniqueNameGenerator() {
    name_.append("a00000000");
  }

  void increment() {
    increment_impl(name_.rbegin());
  }

  std::string const& value() {
    return name_;
  }

  std::string const& next() {
    increment();
    return name_;
  }

 private:
  void increment_impl(std::string::reverse_iterator pos) {
    if(*pos == 'a') {
      return;
    }

    if(*pos == '9') {
      *pos = 0;
      increment_impl(++pos);
    }
    else {
      (*pos)++;
    }
  }
  std::string name_;
};

void fsdb_add_file(benchmark::State& state) {
  DatabaseGenerator builder;
  fsdb::Database db = builder.build_recursive(5, static_cast<int>(state.range()));
  UniqueNameGenerator gen_name;
  for(auto _ : state) {
    db.add_file(
        db.root(),
        fsdb::RecordProperties(gen_name.next()).size(1).modified(1).created(1).accessed(1));
  }
}
BENCHMARK(fsdb_add_file)->Arg(3)->Arg(4)->Arg(5)->Arg(6)->Arg(7);

void fsdb_add_remove_file(benchmark::State& state) {
  DatabaseGenerator builder;
  fsdb::Database db = builder.build_recursive_with_ordinals(
      5,
      static_cast<int>(state.range()));
  UniqueNameGenerator gen_name;
  for(auto _ : state) {
    auto new_file = db.add_file(
        db.root(),
        fsdb::RecordProperties(gen_name.next()).size(1).modified(1).created(1).accessed(1));
    db.remove(new_file);
  }
}
BENCHMARK(fsdb_add_remove_file)->Arg(3)->Arg(4)->Arg(5)->Arg(6)->Arg(7);

void fsdb_add_directory(benchmark::State& state) {
  DatabaseGenerator builder;
  fsdb::Database db = builder.build_recursive_with_ordinals(
      5,
      static_cast<int>(state.range()));
  UniqueNameGenerator gen_name;
  for(auto _ : state) {
    db.add_directory(
        db.root(),
        fsdb::RecordProperties(gen_name.next()).size(1).modified(1).created(1).accessed(1));
  }
}
BENCHMARK(fsdb_add_directory)->Arg(3)->Arg(4)->Arg(5)->Arg(6)->Arg(7);

void fsdb_add_remove_directory(benchmark::State& state) {
  DatabaseGenerator builder;
  fsdb::Database db = builder.build_recursive_with_ordinals(
      5,
      static_cast<int>(state.range()));
  UniqueNameGenerator gen_name;
  for(auto _ : state) {
    auto new_dir = db.add_directory(
        db.root(),
        fsdb::RecordProperties(gen_name.next()).size(1).modified(1).created(1).accessed(1));
    db.remove(new_dir);
  }
}
BENCHMARK(fsdb_add_remove_directory)->Arg(3)->Arg(4)->Arg(5)->Arg(6)->Arg(7);

void fsdb_compute_directory_sizes(benchmark::State& state) {
  fsdb::Database db(fsdb::DatabaseCreationInfo().track_size_ordinal(true));
  build_db_by_file_count(db, state.range(0), 10);
  for(auto _ : state) {
    fsdb::compute_directory_sizes(db);
  }
}
BENCHMARK(fsdb_compute_directory_sizes)->RangeMultiplier(4)->Range(kMinRecords, kMaxRecords);

// -----------------------------------------------------------------------------
// Ordinal maintenance on large databases.
//
// These exercise the paths that keep ordinals sorted as a live filesystem
// changes: GenericOrdinal::handle_record_changed (renames and attribute
// updates) and GenericOrdinal::resolve (bulk adds), plus Ordinal::prepare.

namespace {

#if FSDB_BENCH_LONG_TESTS
constexpr std::array<std::int64_t, 3> kLargeRecordCounts = {
    100'000,
    1'000'000,
    10'000'000};
#else
constexpr std::array<std::int64_t, 2> kLargeRecordCounts = {100'000, 1'000'000};
#endif

// Generates names, sizes and times with few duplicates. DatabaseGenerator
// produces very few distinct names and sizes, which makes GenericOrdinal::find
// scan long runs of equivalent records and hides the cost of maintaining the
// ordinals.
class RandomRecordGenerator {
 public:
  explicit RandomRecordGenerator(std::uint64_t seed)
      : rng_(seed) {
  }

  std::string name() {
    static constexpr std::string_view kChars =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    static constexpr std::array<char const*, 8> kExtensions =
        {"", ".txt", ".cpp", ".h", ".png", ".json", ".md", ".o"};
    std::string result;
    int const length = std::uniform_int_distribution<int>(6, 14)(rng_);
    for(int i = 0; i < length; ++i) {
      result += kChars[std::uniform_int_distribution<int>(
          0,
          static_cast<int>(kChars.size()) - 1)(rng_)];
    }
    result += kExtensions[std::uniform_int_distribution<std::size_t>(
        0,
        kExtensions.size() - 1)(rng_)];
    return result;
  }

  std::uint64_t size() {
    // Log-normal centred around 8KiB.
    return static_cast<std::uint64_t>(
        std::exp(std::normal_distribution<double>(9.0, 2.5)(rng_)));
  }

  std::time_t time() {
    // Some time in the last 10 years.
    return std::uniform_int_distribution<std::time_t>(
        1'470'000'000,
        1'785'000'000)(rng_);
  }

  std::size_t index(std::size_t count) {
    return std::uniform_int_distribution<std::size_t>(0, count - 1)(rng_);
  }

 private:
  std::mt19937_64 rng_;
};

// A database with every ordinal tracked, about 16 files per directory, and
// directories in a random tree. Built once per size and shared because it
// takes a while to build. Benchmarks may rename and update records but must
// leave the number of records unchanged.
struct LargeDatabase {
  fsdb::Database db;
  std::vector<fsdb::File> files;
  std::vector<fsdb::Directory> directories;
  // Benchmarks that change records must draw their changes from here.
  // Benchmark functions run several times (to pick an iteration count, and
  // once per repetition) against the same database, so a generator local to
  // the function would replay the same changes. Records would then already
  // have their new values, and the changes wouldn't move anything.
  RandomRecordGenerator changes{0xC4A6};

  static LargeDatabase& get(std::size_t num_records) {
    static std::map<std::size_t, std::unique_ptr<LargeDatabase>> cache;
    auto& entry = cache[num_records];
    if(!entry) {
      entry = std::make_unique<LargeDatabase>(num_records);
    }
    return *entry;
  }

  explicit LargeDatabase(std::size_t num_records)
      : db(fsdb::DatabaseCreationInfo()
               .track_name_ordinal(true)
               .track_size_ordinal(true)
               .track_created_ordinal(true)
               .track_accessed_ordinal(true)
               .track_modified_ordinal(true)) {
    RandomRecordGenerator gen(0xF5DB);
    auto const props = [&gen](std::string const& name) {
      return fsdb::RecordProperties(name)
          .size(gen.size())
          .created(gen.time())
          .accessed(gen.time())
          .modified(gen.time());
    };

    directories.push_back(db.add_directory(db.root(), props("root")));
    std::size_t const num_directories = std::max<std::size_t>(num_records / 17, 1);
    std::size_t const num_files = num_records - num_directories;
    {
      auto adder = db.begin_bulk_add();
      while(directories.size() < num_directories) {
        auto parent = directories[gen.index(directories.size())];
        directories.push_back(
            adder.add_directory_unordered(parent, props(gen.name())));
      }
      for(std::size_t i = 0; i < num_files; ++i) {
        auto parent = directories[gen.index(directories.size())];
        files.push_back(adder.add_file_unordered(parent, props(gen.name())));
      }
    }
  }
};

void register_large(benchmark::Benchmark* bm) {
  for(auto count : kLargeRecordCounts) {
    bm->Arg(count);
  }
  bm->Unit(benchmark::kMicrosecond);
}

} // namespace

// A file is renamed: GenericOrdinal::handle_record_changed on the name and
// path ordinals.
void fsdb_rename_file(benchmark::State& state) {
  auto& large = LargeDatabase::get(state.range(0));
  auto& gen = large.changes;
  std::vector<std::string> names(4096);
  for(auto& name : names) {
    name = gen.name();
  }

  for(auto _ : state) {
    auto file = large.files[gen.index(large.files.size())];
    large.db.rename(file, names[gen.index(names.size())]);
  }
}
BENCHMARK(fsdb_rename_file)->Apply(register_large);

// A file is added to a random directory and removed again: GenericOrdinal::add
// and find on every ordinal, including the path ordinal at a realistic depth.
void fsdb_add_remove_file_large(benchmark::State& state) {
  auto& large = LargeDatabase::get(state.range(0));
  auto& gen = large.changes;
  std::vector<std::string> names(4096);
  for(auto& name : names) {
    name = gen.name();
  }

  for(auto const _ : state) {
    auto const parent = large.directories[gen.index(large.directories.size())];
    auto const file = large.db.add_file(
        parent,
        fsdb::RecordProperties(names[gen.index(names.size())])
            .size(gen.size())
            .created(gen.time())
            .accessed(gen.time())
            .modified(gen.time()));
    large.db.remove(file);
  }
}
BENCHMARK(fsdb_add_remove_file_large)->Apply(register_large);

// A file is looked up by its path: a search of the path ordinal that compares
// the path with each record it probes.
void fsdb_find_file_by_path_large(benchmark::State& state) {
  auto& large = LargeDatabase::get(state.range(0));
  auto& gen = large.changes;
  std::vector<std::string> paths(4096);
  for(auto& path : paths) {
    auto file = large.files[gen.index(large.files.size())];
    path = file.path(large.db).string();
  }

  for(auto _ : state) {
    auto found = large.db.find_file(paths[gen.index(paths.size())]);
    benchmark::DoNotOptimize(found);
  }
}
BENCHMARK(fsdb_find_file_by_path_large)->Apply(register_large);

// The directories that the descendant benchmarks look up, chosen at random
// so that consecutive lookups take different paths through the code, as they
// do in use. Repeating one small lookup lets the CPU learn it, and the results
// then depend on how the code happens to be laid out.
std::vector<fsdb::Directory> random_directories(LargeDatabase& large) {
  std::vector<fsdb::Directory> result(4096);
  for(auto& dir : result) {
    dir = large.directories[large.changes.index(large.directories.size())];
  }
  return result;
}

// Finds a directory's descendants without copying them: the path ordinal
// search for the directory, then PathOrdinal::get_descendant_range.
void fsdb_find_descendants_large(benchmark::State& state) {
  auto& large = LargeDatabase::get(state.range(0));
  auto const directories = random_directories(large);
  std::size_t next = 0;
  for(auto _ : state) {
    auto count = fsdb::descendant_count(
        large.db,
        directories[next++ % directories.size()]);
    benchmark::DoNotOptimize(count);
  }
}
BENCHMARK(fsdb_find_descendants_large)->Apply(register_large);

// As above, and copies the descendants out.
void fsdb_get_descendants_large(benchmark::State& state) {
  auto& large = LargeDatabase::get(state.range(0));
  auto const directories = random_directories(large);
  std::vector<fsdb::Record> descendants;
  std::size_t next = 0;
  for(auto const _ : state) {
    descendants.clear();
    fsdb::for_each_descendant(
        large.db,
        directories[next++ % directories.size()],
        [&](fsdb::Record rec) { descendants.push_back(rec); });
    benchmark::DoNotOptimize(descendants.data());
  }
}
BENCHMARK(fsdb_get_descendants_large)->Apply(register_large);

// Visits the children of a random directory.
void fsdb_for_each_child_large(benchmark::State& state) {
  auto& large = LargeDatabase::get(state.range(0));
  auto const directories = random_directories(large);
  std::size_t next = 0;
  for(auto const _ : state) {
    std::size_t count = 0;
    fsdb::for_each_child(
        large.db,
        directories[next++ % directories.size()],
        [&](fsdb::Record) { ++count; });
    benchmark::DoNotOptimize(count);
  }
}
BENCHMARK(fsdb_for_each_child_large)->Apply(register_large);

// Visits the children of the root, which are spread through the whole path
// ordinal.
void fsdb_for_each_child_of_root_large(benchmark::State& state) {
  auto const& large = LargeDatabase::get(state.range(0));
  for(auto const _ : state) {
    std::size_t count = 0;
    fsdb::for_each_child(large.db, large.db.root(), [&](fsdb::Record) {
      ++count;
    });
    benchmark::DoNotOptimize(count);
  }
}
BENCHMARK(fsdb_for_each_child_of_root_large)->Apply(register_large);

// A file changes size: GenericOrdinal::handle_record_changed on the size
// ordinal.
void fsdb_update_file_size(benchmark::State& state) {
  auto& large = LargeDatabase::get(state.range(0));
  auto& gen = large.changes;
  for(auto _ : state) {
    auto file = large.files[gen.index(large.files.size())];
    large.db.set_size(file, gen.size());
  }
}
BENCHMARK(fsdb_update_file_size)->Apply(register_large);

// A file is modified: GenericOrdinal::handle_record_changed on the modified
// ordinal.
void fsdb_update_file_modified(benchmark::State& state) {
  auto& large = LargeDatabase::get(state.range(0));
  auto& gen = large.changes;
  for(auto _ : state) {
    auto file = large.files[gen.index(large.files.size())];
    large.db.set_modified(file, gen.time());
  }
}
BENCHMARK(fsdb_update_file_modified)->Apply(register_large);

// A batch of files arrives from the collector: GenericOrdinal::resolve on
// every ordinal. The files are removed afterwards, untimed, so the database
// stays the same size.
void fsdb_bulk_add_files(benchmark::State& state) {
  auto& large = LargeDatabase::get(state.range(0));
  auto const batch_size = static_cast<std::size_t>(state.range(1));
  auto& gen = large.changes;
  std::vector<std::string> names(batch_size);
  for(auto& name : names) {
    name = gen.name();
  }
  std::vector<fsdb::File> added;
  added.reserve(batch_size);

  for(auto const _ : state) {
    {
      auto adder = large.db.begin_bulk_add();
      for(auto const& name : names) {
        auto const parent = large.directories[gen.index(large.directories.size())];
        added.push_back(adder.add_file_unordered(
            parent,
            fsdb::RecordProperties(name)
                .size(gen.size())
                .created(gen.time())
                .accessed(gen.time())
                .modified(gen.time())));
      }
      // Ordinals are resolved when the adder is destroyed.
    }

    state.PauseTiming();
    // Remove newest first, so each removal is of the last file in the table.
    for(auto const& it : std::views::reverse(added)) {
      large.db.remove(it);
    }
    added.clear();
    state.ResumeTiming();
  }
}
BENCHMARK(fsdb_bulk_add_files)
    ->ArgsProduct(
        {{kLargeRecordCounts.begin(), kLargeRecordCounts.end()},
         {1024, 4 * 1024LL, 16 * 1024LL, 64 * 1024LL, 256 * 1024LL}})
    ->ArgNames({"records", "batch"})
    ->Unit(benchmark::kMillisecond);

// Rebuilding an ordinal from scratch: Ordinal::prepare.
void fsdb_generate_size_ordinal_large(benchmark::State& state) {
  auto& large = LargeDatabase::get(state.range(0));
  for(auto _ : state) {
    large.db.generate_ordinal(fsdb::RecordAttribute::Size);
  }
}
BENCHMARK(fsdb_generate_size_ordinal_large)->Apply(register_large);

// Rebuilding the path ordinal from scratch: Ordinal::prepare.
void fsdb_generate_path_ordinal_large(benchmark::State& state) {
  auto& large = LargeDatabase::get(state.range(0));
  for(auto _ : state) {
    large.db.generate_ordinal(fsdb::RecordAttribute::Path);
  }
}
BENCHMARK(fsdb_generate_path_ordinal_large)->Apply(register_large);

} // namespace

// A view of the records matching a filter, made from scratch, for each kind
// of term: text on names, text on paths, an expression on names and an
// expression on paths. The generated names are all different, so matching
// once for each name saves nothing.
void fsdb_make_filtered_view_large(benchmark::State& state) {
  auto& large = LargeDatabase::get(state.range(0));
  fsdb::ViewFilter filter;
  switch(state.range(1)) {
    case 0:
      filter = fsdb::ViewFilter::terms({"ab"}).match_paths(true);
      break;
    case 1:
      filter = fsdb::ViewFilter::terms({"b/ab"});
      break;
    case 2:
      filter = fsdb::ViewFilter::regex("a.*b\\.txt$").match_paths(true);
      break;
    case 3:
      filter = fsdb::ViewFilter::regex("/a[^/]*/[^/]*\\.md$");
      break;
    case 4:
      // Fails at the first character, so it's mostly making the paths.
      filter = fsdb::ViewFilter::regex("^~/");
      break;
    default:
      break;
  }
  std::size_t found = 0;
  for(auto _ : state) {
    fsdb::View view = large.db.make_view(fsdb::RecordAttribute::Path, filter);
    found = view.size();
    benchmark::DoNotOptimize(found);
  }
  state.counters["found"] = static_cast<double>(found);
}
BENCHMARK(fsdb_make_filtered_view_large)
    ->ArgsProduct({{1'000'000, 10'000'000}, {0, 1, 2, 3, 4}})
    ->ArgNames({"records", "term"})
    ->Unit(benchmark::kMillisecond);

// Run the benchmark
BENCHMARK_MAIN();
