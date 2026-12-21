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
#include <boost/test/unit_test.hpp>

#include <array>
#include <condition_variable>
#include <deque>
#include <functional>
#include <iterator>
#include <mutex>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "DatabaseGenerator.hpp"
#include "OrdinalChecks.hpp"
#include "RecordCompare.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Ordinal.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/SortRecords.hpp"

namespace {

class ThreadPool {
 public:
  explicit ThreadPool(unsigned count) {
    for(unsigned i = 0; i < count; ++i) {
      threads_.emplace_back([this] { work(); });
    }
  }

  ~ThreadPool() {
    {
      std::scoped_lock lock(mutex_);
      stopping_ = true;
    }
    ready_.notify_all();
    for(auto& thread : threads_) {
      thread.join();
    }
  }

  void submit(std::function<void()> task) {
    {
      std::scoped_lock lock(mutex_);
      tasks_.push_back(std::move(task));
    }
    ready_.notify_one();
  }

 private:
  void work() {
    for(;;) {
      std::function<void()> task;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        ready_.wait(lock, [this] { return stopping_ || !tasks_.empty(); });
        if(tasks_.empty()) {
          return;
        }
        task = std::move(tasks_.front());
        tasks_.pop_front();
      }
      task();
    }
  }

  std::mutex mutex_;
  std::condition_variable ready_;
  std::deque<std::function<void()>> tasks_;
  bool stopping_ = false;
  std::vector<std::thread> threads_;
};

constexpr std::array kOrdinalAttributes = {
    fsdb::RecordAttribute::Name,
    fsdb::RecordAttribute::Path,
    fsdb::RecordAttribute::Size,
    fsdb::RecordAttribute::ModifiedDate,
    fsdb::RecordAttribute::CreatedDate,
    fsdb::RecordAttribute::AccessedDate,
};

// Large enough to be split into several chunks. The generated sizes and dates
// repeat, so the order depends on how ties are broken.
fsdb::Database build_database() {
  DatabaseGenerator generator;
  return generator.build_recursive_with_ordinals(8, 5);
}

std::vector<fsdb::Record> records_of(auto const& records) {
  return std::vector<fsdb::Record>(records.begin(), records.end());
}

std::vector<fsdb::Record> shuffled_records(fsdb::Database const& db) {
  std::vector<fsdb::Record> records;
  for(auto&& file : db.files()) {
    records.emplace_back(file);
  }
  for(auto&& directory : db.directories()) {
    records.emplace_back(directory);
  }
  std::shuffle(records.begin(), records.end(), std::mt19937(42));
  return records;
}

// Runs each task on the calling thread.
struct InlineExecutor {
  void submit(const std::function<void()>& task) {
    task();
  }
};

template <typename Executor>
void check_sort_records(Executor& executor) {
  auto db = build_database();
  auto const records = shuffled_records(db);
  BOOST_TEST_REQUIRE(records.size() > std::size_t{2} * 4096);

  auto const check_attribute = [&](fsdb::RecordAttribute attribute, auto compare) {
    auto sorted = records;
    fsdb::sort_records(db, sorted, attribute, executor);
    BOOST_TEST_INFO("attribute " << static_cast<int>(attribute));
    BOOST_TEST(sorted.size() == records.size());
    BOOST_TEST(std::is_sorted(sorted.begin(), sorted.end(), compare));
  };

  check_attribute(fsdb::RecordAttribute::Name, fsdb::RecordCompareName(db));
  check_attribute(fsdb::RecordAttribute::Path, fsdb::RecordComparePath(db));
  check_attribute(fsdb::RecordAttribute::Size, fsdb::RecordCompareSize(db));
  check_attribute(
      fsdb::RecordAttribute::ModifiedDate,
      fsdb::RecordCompareModifiedDate(db));
  check_attribute(
      fsdb::RecordAttribute::CreatedDate,
      fsdb::RecordCompareCreatedDate(db));
  check_attribute(
      fsdb::RecordAttribute::AccessedDate,
      fsdb::RecordCompareAccessedDate(db));

  // The path ordinal has no ties, so sorting by path matches the ordinal exactly.
  auto sorted_path = records;
  fsdb::sort_records(db, sorted_path, fsdb::RecordAttribute::Path, executor);
  BOOST_TEST(
      records_of(sorted_path) ==
          records_of(db.ordinal(fsdb::RecordAttribute::Path)),
      boost::test_tools::per_element());
}

} // namespace

BOOST_AUTO_TEST_CASE(sort_records_inline) {
  InlineExecutor executor;
  check_sort_records(executor);
}

BOOST_AUTO_TEST_CASE(sort_records_on_thread_pool) {
  ThreadPool executor(4);
  check_sort_records(executor);
}

BOOST_AUTO_TEST_CASE(sort_records_by_size_without_directory_sizes) {
  // Without directory sizes, directories sort before every file, including
  // files of size 0.
  fsdb::DatabaseCreationInfo info;
  info.include_file_size(true).include_directory_size(false);
  fsdb::Database db(info);
  for(int d = 0; d < 20; ++d) {
    std::string const dir_name = "d" + std::to_string(d);
    auto dir = db.add_directory(db.root(), fsdb::RecordProperties(dir_name));
    for(int f = 0; f < 20; ++f) {
      std::string const file_name = "f" + std::to_string(f);
      db.add_file(
          dir,
          fsdb::RecordProperties(file_name).size((d + f) % 4));
    }
  }
  auto records = shuffled_records(db);
  ThreadPool executor(4);
  fsdb::sort_records(db, records, fsdb::RecordAttribute::Size, executor);
  BOOST_TEST(std::ranges::is_sorted(records, fsdb::RecordCompareSize(db)));
  auto first_file = std::ranges::find_if(records, [&](fsdb::Record rec) {
    return rec.is_file();
  });
  BOOST_TEST(std::distance(records.begin(), first_file) == db.directory_count());
}

// Names that are hard to order by a prefix key: many share their first eight
// characters or differ from each other only in case, they're on both sides of
// eight characters long, and they include chars that are negative when char is
// signed. '\x01' has the lowest rank of any char in a name, one above the
// padding of short names.
std::vector<std::string> awkward_names(std::size_t count) {
  static constexpr std::array kPrefixes =
      {"", "SameName", "samename", "SAMEnAMe", "Same"};
  static constexpr std::string_view kChars = "aAbBzZ_ 09\x01\x80\xC3\xA9\xFF";
  std::mt19937 rng(7);
  std::uniform_int_distribution<std::size_t> prefix(0, std::size(kPrefixes) - 1);
  std::uniform_int_distribution<std::size_t> character(0, kChars.size() - 1);
  std::uniform_int_distribution<int> length(0, 10);
  std::vector<std::string> names;
  for(std::size_t i = 0; i < count; ++i) {
    std::string name = kPrefixes[prefix(rng)];
    for(int n = length(rng); n > 0; --n) {
      name.push_back(kChars[character(rng)]);
    }
    if(name.empty()) {
      name.push_back('a');
    }
    names.push_back(std::move(name));
  }
  return names;
}

BOOST_AUTO_TEST_CASE(sort_records_by_name_with_awkward_names) {
  fsdb::DatabaseCreationInfo info;
  info.track_name_ordinal(true);
  fsdb::Database db(info);
  auto const names = awkward_names(6000);
  {
    auto adder = db.begin_bulk_add();
    std::vector<fsdb::Directory> directories{db.root()};
    // Siblings never share a name, so names that one parent already has are
    // skipped. The same names still come up in other directories.
    std::set<std::pair<fsdb::Directory, std::string>> used;
    for(std::size_t i = 0; i < names.size(); ++i) {
      auto parent = directories[i % directories.size()];
      if(!used.emplace(parent, names[i]).second) {
        continue;
      }
      fsdb::RecordProperties const props(names[i]);
      if(i % 5 == 0) {
        directories.push_back(adder.add_directory_unordered(parent, props));
      }
      else {
        adder.add_file_unordered(parent, props);
      }
    }
  }

  fsdb::RecordCompareName compare(db);
  auto const check_name_ordinal = [&] {
    BOOST_TEST(
        std::is_sorted(
            db.ordinal(fsdb::RecordAttribute::Name).begin(),
            db.ordinal(fsdb::RecordAttribute::Name).end(),
            compare));
    BOOST_TEST(
        ordinal_checks::count_misordered_ties(
            db,
            db.ordinal(fsdb::RecordAttribute::Name),
            compare) == 0);
  };
  check_name_ordinal();
  ThreadPool executor(4);
  db.generate_ordinal(fsdb::RecordAttribute::Name, executor);
  check_name_ordinal();

  auto records = shuffled_records(db);
  fsdb::sort_records(db, records, fsdb::RecordAttribute::Name, executor);
  BOOST_TEST(std::ranges::is_sorted(records, compare));
}

// A random tree, so groups have different sizes and depths vary, with the
// awkward names, skipping any that a parent already has. Sorting by path must
// give exactly the order std::sort gives with RecordComparePath.
BOOST_AUTO_TEST_CASE(sort_records_by_path_matches_comparison_sort) {
  fsdb::Database db;
  auto const names = awkward_names(20000);
  {
    auto adder = db.begin_bulk_add();
    adder.skip_resolve(true);
    std::mt19937 rng(11);
    std::vector<fsdb::Directory> directories{db.root()};
    std::set<std::pair<fsdb::Directory, std::string>> used;
    for(std::size_t i = 0; i < names.size(); ++i) {
      auto parent = directories[std::uniform_int_distribution<std::size_t>(
          0,
          directories.size() - 1)(rng)];
      if(!used.emplace(parent, names[i]).second) {
        continue;
      }
      fsdb::RecordProperties const props(names[i]);
      if(i % 4 == 0) {
        directories.push_back(adder.add_directory_unordered(parent, props));
      }
      else {
        adder.add_file_unordered(parent, props);
      }
    }
  }

  auto const records = shuffled_records(db);
  auto const every = [&](std::size_t n) {
    std::vector<fsdb::Record> result;
    for(std::size_t i = 0; i < records.size(); i += n) {
      result.push_back(records[i]);
    }
    return result;
  };
  auto const only = [&](auto&& keep) {
    std::vector<fsdb::Record> result;
    std::copy_if(records.begin(), records.end(), std::back_inserter(result), keep);
    return result;
  };

  // All but the first leave out some of the directories above the records.
  std::vector<std::pair<char const*, std::vector<fsdb::Record>>> const subsets = {
      {"all", records},
      {"files", only([&](fsdb::Record rec) { return rec.is_file(); })},
      {"directories", only([&](fsdb::Record rec) { return rec.is_directory(); })},
      {"every third", every(3)},
      {"every hundredth", every(100)},
      {"one", every(records.size())},
      {"none", {}},
  };

  ThreadPool executor(4);
  for(auto const& [name, subset] : subsets) {
    BOOST_TEST_INFO("subset " << name);
    auto expected = subset;
    std::ranges::sort(expected, fsdb::RecordComparePath(db));
    auto sorted = subset;
    fsdb::sort_records(db, sorted, fsdb::RecordAttribute::Path, executor);
    BOOST_TEST(
        records_of(sorted) == records_of(expected),
        boost::test_tools::per_element());
  }
}

BOOST_AUTO_TEST_CASE(sort_records_rejects_none) {
  auto db = DatabaseGenerator().build_recursive(2, 2);
  auto records = shuffled_records(db);
  BOOST_CHECK_THROW(
      fsdb::sort_records(db, records, fsdb::RecordAttribute::None),
      std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(generate_ordinals_on_thread_pool_matches_resolve) {
  // The ordinals are built by resolve as the records are added. Generating
  // them again on a thread pool must give the same order.
  auto db = build_database();
  std::vector<std::vector<fsdb::Record>> expected;
  expected.reserve(kOrdinalAttributes.size());
  for(auto attribute : kOrdinalAttributes) {
    expected.push_back(records_of(db.ordinal(attribute)));
  }

  ThreadPool executor(4);
  db.generate_all_ordinals(executor);
  for(std::size_t i = 0; i < std::size(kOrdinalAttributes); ++i) {
    BOOST_TEST_INFO("attribute " << static_cast<int>(kOrdinalAttributes[i]));
    BOOST_TEST(
        records_of(db.ordinal(kOrdinalAttributes[i])) == expected[i],
        boost::test_tools::per_element());
  }
}
