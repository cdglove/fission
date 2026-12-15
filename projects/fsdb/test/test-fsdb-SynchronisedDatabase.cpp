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

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "fsdb/Database.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/SynchronisedDatabase.hpp"
#include "fsdb/View.hpp"

namespace {

using namespace std::chrono_literals;
using fsdb::SynchronisedDatabase;
using fsdb::SynchronisedView;
using Reader = SynchronisedDatabase::Reader;
using Upgrader = SynchronisedDatabase::Upgrader;
using Writer = SynchronisedDatabase::Writer;

// Long enough that a thread that should be blocked would have got through.
constexpr auto kBlockedFor = 100ms;

static_assert(
    std::is_same_v<decltype(*std::declval<Reader&>()), fsdb::Database const&>);
static_assert(
    std::is_same_v<decltype(*std::declval<Upgrader&>()), fsdb::Database const&>);
static_assert(std::is_same_v<decltype(*std::declval<Writer&>()), fsdb::Database&>);
static_assert(
    std::is_same_v<decltype(std::declval<Reader&>().operator->()), fsdb::Database const*>);
static_assert(
    std::is_same_v<decltype(std::declval<Upgrader&>().operator->()), fsdb::Database const*>);
static_assert(
    std::is_same_v<decltype(std::declval<Writer&>().operator->()), fsdb::Database*>);

static_assert(!std::is_copy_constructible_v<Reader>);
static_assert(!std::is_copy_constructible_v<Upgrader>);
static_assert(!std::is_copy_constructible_v<Writer>);
static_assert(!std::is_copy_assignable_v<Reader>);
static_assert(!std::is_copy_assignable_v<Upgrader>);
static_assert(!std::is_copy_assignable_v<Writer>);
static_assert(std::is_move_constructible_v<Reader>);
static_assert(std::is_move_constructible_v<Upgrader>);
static_assert(std::is_move_constructible_v<Writer>);

// Needs a template for the failure to be a false requirement rather than an
// error. compact and make_view are not const on Database.
template <typename L>
concept CanCompact = requires(L& l) { l->compact(); };
template <typename L>
concept CanMakeView = requires(L& l) {
  l->make_view(fsdb::RecordAttribute::Name);
};

static_assert(!CanCompact<Reader>);
static_assert(!CanCompact<Upgrader>);
static_assert(CanCompact<Writer>);
static_assert(!CanMakeView<Reader>);
static_assert(!CanMakeView<Upgrader>);
static_assert(CanMakeView<Writer>);

void add_files(fsdb::Database& d, std::vector<std::string> const& names) {
  for(std::string const& name : names) {
    d.add_file(d.root(), fsdb::RecordProperties(name));
  }
}

std::vector<fsdb::Record> records(fsdb::View const& view) {
  return {view.begin(), view.end()};
}

// Runs fn on another thread and returns whether it finished within the time.
template <typename Fn>
bool finishes_within(std::chrono::milliseconds time, Fn&& fn) {
  auto f = std::async(std::launch::async, std::forward<Fn>(fn));
  return f.wait_for(time) == std::future_status::ready;
}

} // namespace

BOOST_AUTO_TEST_SUITE(SynchronisedDatabaseLocks)

BOOST_AUTO_TEST_CASE(upgrader_lets_readers_in) {
  SynchronisedDatabase db;
  auto const upgrader = db.upgrader();
  auto read = std::async(std::launch::async, [&] {
    auto reader = db.reader();
    return reader->record_count();
  });
  BOOST_REQUIRE((read.wait_for(5s) == std::future_status::ready));
  BOOST_TEST(read.get() == upgrader->record_count());
}

BOOST_AUTO_TEST_CASE(upgrader_keeps_writers_out_until_released) {
  SynchronisedDatabase db;
  std::atomic<bool> wrote = false;
  std::future<void> write;
  {
    auto const upgrader = db.upgrader();
    write = std::async(std::launch::async, [&] {
      auto writer = db.writer();
      wrote = true;
    });
    BOOST_TEST((write.wait_for(kBlockedFor) == std::future_status::timeout));
    BOOST_TEST(!wrote);
  }
  BOOST_REQUIRE((write.wait_for(5s) == std::future_status::ready));
  BOOST_TEST(wrote);
}

BOOST_AUTO_TEST_CASE(upgrade_waits_for_readers) {
  SynchronisedDatabase db;
  auto upgrader = db.upgrader();
  std::promise<void> reading;
  std::promise<void> finish_reading;
  auto read = std::async(std::launch::async, [&] {
    auto reader = db.reader();
    reading.set_value();
    finish_reading.get_future().wait();
  });
  reading.get_future().wait();

  std::atomic<bool> upgraded = false;
  auto const upgrade = std::async(std::launch::async, [&] {
    auto writer = db.upgrade(std::move(upgrader));
    upgraded = true;
  });
  BOOST_TEST((upgrade.wait_for(kBlockedFor) == std::future_status::timeout));
  BOOST_TEST(!upgraded);
  finish_reading.set_value();
  BOOST_REQUIRE((upgrade.wait_for(5s) == std::future_status::ready));
  BOOST_TEST(upgraded);
  read.get();
}

// Making a view takes over the upgrader, which isn't held afterwards.
BOOST_AUTO_TEST_CASE(make_view_releases_upgrader) {
  SynchronisedDatabase db;
  SynchronisedView view;
  view.exchange(db.make_view(db.upgrader(), fsdb::RecordAttribute::Name));
  BOOST_TEST(finishes_within(5s, [&] { auto second = db.writer(); }));
  {
    auto reader = db.reader();
    BOOST_TEST(view.get(reader).valid());
  }
  auto writer = db.writer();
  view.reset(writer);
}

BOOST_AUTO_TEST_CASE(upgrade_gives_writer_and_releases_upgrader) {
  SynchronisedDatabase db;
  auto upgrader = db.upgrader();
  {
    auto writer = db.upgrade(std::move(upgrader));
    add_files(*writer, {"a", "b"});
    BOOST_TEST(writer->record_count() == 2u);
  }
  // The moved-from upgrader no longer holds the lock, so another can be taken
  // once the writer has gone.
  BOOST_TEST(finishes_within(5s, [&] { auto second = db.upgrader(); }));
  auto reader = db.reader();
  BOOST_TEST(reader->record_count() == 2u);
}

BOOST_AUTO_TEST_CASE(upgrader_blocked_while_writer_from_upgrade_held) {
  SynchronisedDatabase db;
  auto upgrader = db.upgrader();
  auto writer = db.upgrade(std::move(upgrader));
  std::future<void> const second = std::async(std::launch::async, [&] {
    auto u = db.upgrader();
  });
  BOOST_TEST((second.wait_for(kBlockedFor) == std::future_status::timeout));
  writer.unlock();
  BOOST_REQUIRE((second.wait_for(5s) == std::future_status::ready));
}

BOOST_AUTO_TEST_CASE(reader_unlock_lets_writer_in) {
  SynchronisedDatabase db;
  auto reader = db.reader();
  std::future<void> const write = std::async(std::launch::async, [&] {
    auto w = db.writer();
  });
  BOOST_TEST((write.wait_for(kBlockedFor) == std::future_status::timeout));
  reader.unlock();
  BOOST_REQUIRE((write.wait_for(5s) == std::future_status::ready));
}

BOOST_AUTO_TEST_CASE(upgrader_unlock_lets_writer_in) {
  SynchronisedDatabase db;
  auto upgrader = db.upgrader();
  std::future<void> const write = std::async(std::launch::async, [&] {
    auto w = db.writer();
  });
  BOOST_TEST((write.wait_for(kBlockedFor) == std::future_status::timeout));
  upgrader.unlock();
  BOOST_REQUIRE((write.wait_for(5s) == std::future_status::ready));
}

BOOST_AUTO_TEST_CASE(writer_unlock_lets_reader_in) {
  SynchronisedDatabase db;
  auto writer = db.writer();
  std::future<void> const read = std::async(std::launch::async, [&] {
    auto r = db.reader();
  });
  BOOST_TEST((read.wait_for(kBlockedFor) == std::future_status::timeout));
  writer.unlock();
  BOOST_REQUIRE((read.wait_for(5s) == std::future_status::ready));
}

BOOST_AUTO_TEST_CASE(moved_reader_keeps_database_locked) {
  SynchronisedDatabase db;
  {
    auto writer = db.writer();
    add_files(*writer, {"a"});
  }
  std::optional<Reader> moved;
  std::future<void> write;
  {
    Reader reader = db.reader();
    moved.emplace(std::move(reader));
    BOOST_TEST((*moved)->record_count() == 1u);
    write = std::async(std::launch::async, [&] { auto w = db.writer(); });
    // The moved-from reader going doesn't release the lock.
  }
  BOOST_TEST((write.wait_for(kBlockedFor) == std::future_status::timeout));
  moved.reset();
  BOOST_REQUIRE((write.wait_for(5s) == std::future_status::ready));
}

BOOST_AUTO_TEST_CASE(moved_upgrader_keeps_database_locked) {
  SynchronisedDatabase db;
  std::optional<Upgrader> moved;
  std::future<void> write;
  {
    Upgrader upgrader = db.upgrader();
    moved.emplace(std::move(upgrader));
    BOOST_TEST((*moved)->record_count() == 0u);
    write = std::async(std::launch::async, [&] { auto w = db.writer(); });
  }
  BOOST_TEST((write.wait_for(kBlockedFor) == std::future_status::timeout));
  moved.reset();
  BOOST_REQUIRE((write.wait_for(5s) == std::future_status::ready));
}

BOOST_AUTO_TEST_CASE(moved_writer_keeps_database_locked) {
  SynchronisedDatabase db;
  std::optional<Writer> moved;
  std::future<void> write;
  {
    Writer writer = db.writer();
    moved.emplace(std::move(writer));
    add_files(**moved, {"a"});
    BOOST_TEST((*moved)->record_count() == 1u);
    write = std::async(std::launch::async, [&] { auto w = db.writer(); });
  }
  BOOST_TEST((write.wait_for(kBlockedFor) == std::future_status::timeout));
  moved.reset();
  BOOST_REQUIRE((write.wait_for(5s) == std::future_status::ready));
}

// Views made under the upgrade lock while another thread keeps changing the
// database each match a view made afterwards, once the changes stop: none
// misses a change, because none can come between preparing a view and making
// it.
BOOST_AUTO_TEST_CASE(views_made_while_changing_miss_nothing) {
  SynchronisedDatabase db;
  std::vector<fsdb::Directory> dirs;
  {
    auto d = db.writer();
    for(int i = 0; i != 8; ++i) {
      std::string const name = "dir" + std::to_string(i);
      dirs.push_back(d->add_directory(d->root(), fsdb::RecordProperties(name)));
    }
  }

  struct Spec {
    fsdb::RecordAttribute sort;
    std::optional<fsdb::ViewFilter> filter;
  };
  std::vector<Spec> const specs = {
      {.sort = fsdb::RecordAttribute::Path, .filter = std::nullopt},
      {.sort = fsdb::RecordAttribute::Name, .filter = std::nullopt},
      {.sort = fsdb::RecordAttribute::Path,
       .filter = fsdb::ViewFilter::terms({"1"})},
      {.sort = fsdb::RecordAttribute::Name,
       .filter = fsdb::ViewFilter::terms({"2"}).match_paths(true)},
  };

  // The changes stop at a thousand files, so the views don't take longer and
  // longer to sort while the test runs. The changes take the writer lock again
  // as soon as they release it, which would keep the thread making views
  // waiting without the gate the locks are taken through.
  constexpr std::size_t kMaxFiles = 1000;
  std::atomic<bool> stop = false;
  auto changes = std::async(std::launch::async, [&] {
    std::vector<fsdb::File> files;
    for(int i = 0; !stop; ++i) {
      {
        auto d = db.writer();
        fsdb::Directory const dir = dirs[i % dirs.size()];
        if(i % 5 == 4 && !files.empty()) {
          d->rename(files[i % files.size()], "renamed" + std::to_string(i));
        }
        else if((i % 7 == 6 || files.size() >= kMaxFiles) && !files.empty()) {
          d->remove(files.back());
          files.pop_back();
        }
        else {
          std::string const name = "file" + std::to_string(i);
          files.push_back(d->add_file(dir, fsdb::RecordProperties(name)));
        }
      }
    }
  });

  std::vector<std::pair<Spec, fsdb::View>> made;
  for(int i = 0; i != 200; ++i) {
    Spec const& spec = specs[i % specs.size()];
    made.emplace_back(spec, db.make_view(db.upgrader(), spec.sort, spec.filter));
  }
  stop = true;
  changes.get();

  auto d = db.writer();
  BOOST_TEST(d->record_count() > 0u);
  for(auto& [spec, view] : made) {
    fsdb::View const fresh = d->make_view(spec.sort, spec.filter);
    BOOST_TEST(records(view) == records(fresh), boost::test_tools::per_element());
  }
  // Views are destroyed under the writer lock, before the database.
  made.clear();
}

BOOST_AUTO_TEST_CASE(synchronised_view_matches_database_view) {
  auto const populate = [](fsdb::Database& d) {
    add_files(d, {"pear", "apple", "fig", "banana", "apricot"});
  };
  fsdb::Database plain;
  populate(plain);
  SynchronisedDatabase db;
  {
    auto writer = db.writer();
    populate(*writer);
  }
  fsdb::ViewFilter const filter = fsdb::ViewFilter::terms({"ap"});

  fsdb::View const expected = plain.make_view(fsdb::RecordAttribute::Name, filter);
  SynchronisedView view;
  SynchronisedView refined;
  view.exchange(db.make_view(db.upgrader(), fsdb::RecordAttribute::Name, filter));
  {
    // A refinement of a view of everything.
    SynchronisedView all;
    all.exchange(db.make_view(db.upgrader(), fsdb::RecordAttribute::Name));
    refined.exchange(db.make_refined_view(db.upgrader(), all, filter));
    auto writer = db.writer();
    all.reset(writer);
  }

  auto writer = db.writer();
  BOOST_TEST(expected.size() == 2u);
  // Records belong to their own database, so compare by name.
  auto const names = [](fsdb::Database const& d, fsdb::View const& v) {
    std::vector<std::string> out;
    for(fsdb::Record r : v) {
      out.emplace_back(r.name(d));
    }
    return out;
  };
  BOOST_TEST(
      names(*writer, view.get(writer)) == names(plain, expected),
      boost::test_tools::per_element());
  BOOST_TEST(
      names(*writer, refined.get(writer)) == names(plain, expected),
      boost::test_tools::per_element());
  view.reset(writer);
  refined.reset(writer);
}

BOOST_AUTO_TEST_CASE(reset_lets_database_be_destroyed) {
  SynchronisedView view;
  auto db = std::make_unique<SynchronisedDatabase>();
  view.exchange(db->make_view(db->upgrader(), fsdb::RecordAttribute::Name));
  {
    auto writer = db->writer();
    view.reset(writer);
    BOOST_TEST(!view.get(writer).valid());
  }
  db.reset();
}

BOOST_AUTO_TEST_CASE(take_changes_reports_edits) {
  SynchronisedDatabase db;
  SynchronisedView view;
  {
    auto writer = db.writer();
    add_files(*writer, {"a", "c"});
    view.exchange(writer->make_view(fsdb::RecordAttribute::Name));
    (void)view.take_changes(writer);
    writer->add_file(writer->root(), fsdb::RecordProperties("b"));
  }
  auto reader = db.reader();
  BOOST_TEST(view.get(reader).size() == 3u);
  fsdb::ViewChanges const changes = view.take_changes(reader);
  BOOST_TEST(!changes.reset);
  BOOST_REQUIRE(changes.edits.size() == 1u);
  BOOST_TEST((changes.edits[0].kind == fsdb::ViewEdit::Kind::Inserted));
  BOOST_TEST(changes.edits[0].position == 1u);
  BOOST_TEST(view.take_changes(reader).empty());
  reader.unlock();
  auto writer = db.writer();
  view.reset(writer);
}

BOOST_AUTO_TEST_CASE(constructed_from_database) {
  fsdb::DatabaseCreationInfo info;
  info.include_file_size(true);
  fsdb::Database built(info);
  for(std::string const name : {"a", "b", "c"}) {
    built.add_file(built.root(), fsdb::RecordProperties(name).size(10));
  }
  BOOST_REQUIRE(built.file_columns().has_size());
  SynchronisedDatabase db(std::move(built));
  auto reader = db.reader();
  BOOST_TEST(reader->record_count() == 3u);
  BOOST_TEST(reader->file_columns().has_size());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(SynchronisedDatabaseFairness)

// A thread that takes the writer lock again as soon as it releases it, as
// applying changes one at a time does, doesn't keep readers and upgraders
// waiting: the locks are granted in the order they're asked for.
BOOST_AUTO_TEST_CASE(a_busy_writer_lets_others_in) {
  SynchronisedDatabase db;
  fsdb::Directory dir;
  {
    auto d = db.writer();
    dir = d->add_directory(d->root(), fsdb::RecordProperties("dir"));
  }

  std::atomic<bool> stop = false;
  std::atomic<long> writes = 0;
  auto writer = std::async(std::launch::async, [&] {
    while(!stop) {
      auto d = db.writer();
      d->remove(d->add_file(dir, fsdb::RecordProperties("file")));
      ++writes;
    }
  });

  // Fails rather than waits indefinitely if the writer keeps the others out.
  auto const deadline = std::chrono::steady_clock::now() + 60s;

  // Don't start until the writer is running. Otherwise the loop below can
  // finish before the thread has been scheduled, which tests nothing.
  while(writes == 0 && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }

  int taken = 0;
  for(; taken != 1000 && std::chrono::steady_clock::now() < deadline; ++taken) {
    if(taken % 2 == 0) {
      auto const reader = db.reader();
      BOOST_REQUIRE(reader->directory_count() == 1u);
    }
    else {
      auto const upgrader = db.upgrader();
      BOOST_REQUIRE(upgrader->directory_count() == 1u);
    }
  }
  stop = true;
  writer.get();
  BOOST_TEST(taken == 1000);
  BOOST_TEST(writes > 0);
}

BOOST_AUTO_TEST_CASE(has_waiters_says_whether_a_thread_is_waiting) {
  SynchronisedDatabase db;
  BOOST_TEST(!db.has_waiters());
  auto writer = db.writer();
  BOOST_TEST(!db.has_waiters());

  std::atomic<bool> read = false;
  auto reader = std::async(std::launch::async, [&] {
    auto const lock = db.reader();
    read = true;
  });
  auto const deadline = std::chrono::steady_clock::now() + 10s;
  while(!db.has_waiters() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  BOOST_TEST(db.has_waiters());
  BOOST_TEST(!read);

  writer.unlock();
  reader.get();
  BOOST_TEST(read);
  BOOST_TEST(!db.has_waiters());
}

// A writer that keeps its lock across many changes, letting it go and
// taking it again when the slice is up and a thread is waiting, lets readers
// in, as they go first. As applying changes does.
BOOST_AUTO_TEST_CASE(a_writer_that_relocks_lets_others_in) {
  SynchronisedDatabase db;
  fsdb::Directory dir;
  {
    auto d = db.writer();
    dir = d->add_directory(d->root(), fsdb::RecordProperties("dir"));
  }

  std::atomic<bool> stop = false;
  auto writer = std::async(std::launch::async, [&] {
    auto d = db.writer();
    auto slice_start = std::chrono::steady_clock::now();
    while(!stop) {
      d->remove(d->add_file(dir, fsdb::RecordProperties("file")));
      if(std::chrono::steady_clock::now() - slice_start > 1ms && db.has_waiters()) {
        d.unlock();
        d = db.writer();
        slice_start = std::chrono::steady_clock::now();
      }
    }
  });

  auto const deadline = std::chrono::steady_clock::now() + 60s;
  int taken = 0;
  for(; taken != 200 && std::chrono::steady_clock::now() < deadline; ++taken) {
    auto const reader = db.reader();
    BOOST_REQUIRE(reader->directory_count() == 1u);
  }
  stop = true;
  writer.get();
  BOOST_TEST(taken == 200);
}

BOOST_AUTO_TEST_SUITE_END()
