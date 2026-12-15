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
#ifndef FSDB_SYNCHRONISEDDATABASE_HPP
#define FSDB_SYNCHRONISEDDATABASE_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <boost/assert.hpp>
#include <boost/thread/lock_types.hpp>
#include <boost/thread/shared_mutex.hpp>
#include <optional>
#include <utility>

#include "daily/synchronisation/TicketGate.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/View.hpp"

namespace fsdb {

class SynchronisedDatabase;
class SynchronisedView;

// The locks of a SynchronisedDatabase, which it also names Lock, Reader,
// Upgrader and Writer. They're declared here, rather than nested in it, so
// that code that only passes them around can declare them without including
// this header.

// Any of the locks lets the database be read. Once a lock is released,
// moved from or upgraded, the database can't be reached through it.
class DatabaseLock {
 public:
  Database const& operator*() const {
    BOOST_ASSERT_MSG(db_, "The lock isn't held");
    return *db_;
  }
  Database const* operator->() const {
    BOOST_ASSERT_MSG(db_, "The lock isn't held");
    return db_;
  }

 protected:
  explicit DatabaseLock(Database const& db)
      : db_(&db) {
  }
  DatabaseLock(DatabaseLock&& other) noexcept
      : db_(std::exchange(other.db_, nullptr)) {
  }
  DatabaseLock& operator=(DatabaseLock&& other) noexcept {
    db_ = std::exchange(other.db_, nullptr);
    return *this;
  }
  ~DatabaseLock() = default;

  void forget() {
    db_ = nullptr;
  }

 private:
  Database const* db_;
};

// Reads alongside other readers. Nothing can change the database while it's
// held.
class DatabaseReader final : public DatabaseLock {
 public:
  explicit DatabaseReader(SynchronisedDatabase const& owner);

  // Releases the lock early, rather than at the end of a scope.
  void unlock() {
    forget();
    lock_.unlock();
  }

 private:
  boost::shared_lock<boost::upgrade_mutex> lock_;
};

// Reads alongside readers, but keeps out writers, and other upgraders,
// until it's upgraded to a Writer. So nothing changes between what's read
// under it and what's changed after upgrading, which is what making a view
// needs.
class DatabaseUpgrader final : public DatabaseLock {
 public:
  explicit DatabaseUpgrader(SynchronisedDatabase& owner);

  void unlock() {
    forget();
    lock_.unlock();
  }

 private:
  friend class SynchronisedDatabase;
  boost::upgrade_lock<boost::upgrade_mutex> lock_;
};

// Has the database to itself, so it can be changed.
class DatabaseWriter final : public DatabaseLock {
 public:
  explicit DatabaseWriter(SynchronisedDatabase& owner);
  DatabaseWriter(DatabaseWriter&& other) noexcept
      : DatabaseLock(std::move(other))
      // NOLINTNEXTLINE(bugprone-use-after-move): only the DatabaseLock part was moved
      , db_(std::exchange(other.db_, nullptr))
      , lock_(std::move(other.lock_)) {
  }
  DatabaseWriter& operator=(DatabaseWriter&& other) noexcept {
    DatabaseLock::operator=(std::move(other));
    // NOLINTNEXTLINE(bugprone-use-after-move): only the DatabaseLock part was moved
    db_ = std::exchange(other.db_, nullptr);
    lock_ = std::move(other.lock_);
    return *this;
  }

  // Hide DatabaseLock's, to give access that can change the database.
  // NOLINTBEGIN(bugprone-derived-method-shadowing-base-method)
  Database& operator*() const {
    BOOST_ASSERT_MSG(db_, "The lock isn't held");
    return *db_;
  }
  Database* operator->() const {
    BOOST_ASSERT_MSG(db_, "The lock isn't held");
    return db_;
  }
  // NOLINTEND(bugprone-derived-method-shadowing-base-method)

  void unlock() {
    forget();
    db_ = nullptr;
    lock_.unlock();
  }

 private:
  friend class SynchronisedDatabase;
  // Waits for the readers to finish. No writer can have run since the
  // upgrade lock was taken. Not through the gate, as the thread holds the
  // lock already.
  DatabaseWriter(Database& db, boost::upgrade_lock<boost::upgrade_mutex>&& upgrade)
      : DatabaseLock(db)
      , db_(&db)
      , lock_(std::move(upgrade)) {
  }

  Database* db_;
  boost::unique_lock<boost::upgrade_mutex> lock_;
};

// A Database shared between threads, which is only reached through one of
// its locks. This is a separate library, fsdb::synchronised, so that using a
// Database on one thread doesn't need Boost.Thread.
//
// The locks are granted in the order they're asked for. Boost's upgrade_mutex
// doesn't promise that, and on Linux a thread that takes the writer lock
// again as soon as it's released, as applying changes one at a time does,
// can keep readers waiting indefinitely, as can readers a writer. Every lock
// is taken through a TicketGate, which queues the requests in order. So a
// writer that makes many changes can release its lock and ask for it again
// from time to time, and the threads waiting go first.
class SynchronisedDatabase {
 public:
  using Mutex = boost::upgrade_mutex;

  // The database is made by the caller, which can then decide such things as
  // what its memory is accounted to.
  explicit SynchronisedDatabase(Database db = Database())
      : db_(std::move(db)) {
  }

  SynchronisedDatabase(SynchronisedDatabase const&) = delete;
  SynchronisedDatabase& operator=(SynchronisedDatabase const&) = delete;

  using Lock = DatabaseLock;
  using Reader = DatabaseReader;
  using Upgrader = DatabaseUpgrader;
  using Writer = DatabaseWriter;

  Reader reader() const {
    return Reader(*this);
  }

  Upgrader upgrader() {
    return Upgrader(*this);
  }

  Writer writer() {
    return Writer(*this);
  }

  // Whether a thread is waiting for one of the locks. A writer that makes
  // many changes can check this from time to time, and let its lock go and
  // ask for it again if so, which lets the threads waiting go first. The
  // answer can be out of date by the time it's used.
  bool has_waiters() const {
    return gate_.has_waiters();
  }

  // Takes over upgrader's lock, which it doesn't hold afterwards.
  Writer upgrade(Upgrader&& upgrader) {
    BOOST_ASSERT_MSG(&*upgrader == &db_, "The upgrader is of another database");
    upgrader.forget();
    return {db_, std::move(upgrader.lock_)};
  }

  // Makes a view, finding and sorting its records under upgrader, which lets
  // readers carry on meanwhile, then upgrading it to keep the view up to date,
  // so that no change comes between. upgrader isn't held afterwards. See
  // Database::prepare_view.
  View make_view(
      Upgrader&& upgrader,
      RecordAttribute sort,
      std::optional<ViewFilter> filter = {}) {
    PreparedView prepared = upgrader->prepare_view(sort, std::move(filter));
    return upgrade(std::move(upgrader))->make_view(std::move(prepared));
  }

  template <typename Executor>
  View make_view(
      Upgrader&& upgrader,
      RecordAttribute sort,
      std::optional<ViewFilter> filter,
      Executor& executor) {
    PreparedView prepared = upgrader->prepare_view(sort, std::move(filter), executor);
    return upgrade(std::move(upgrader))->make_view(std::move(prepared));
  }

  // Makes a view of the records of from that filter matches, under upgrader
  // as make_view does. Throws std::invalid_argument unless filter narrows
  // from's filter. See Database::prepare_refined_view.
  View make_refined_view(Upgrader&& upgrader, SynchronisedView const& from, ViewFilter filter);

 private:
  friend class DatabaseReader;
  friend class DatabaseUpgrader;
  friend class DatabaseWriter;

  mutable Mutex mutex_;
  // Every lock is taken through this, apart from upgrading. Readers pass
  // shared requests, and upgraders and writers exclusive ones, as only one
  // of either can hold the lock at a time.
  mutable daily::TicketGate gate_;
  Database db_;
};

inline DatabaseReader::DatabaseReader(SynchronisedDatabase const& owner)
    : DatabaseLock(owner.db_)
    , lock_(owner.gate_.pass_shared([&] {
      return boost::shared_lock<boost::upgrade_mutex>(owner.mutex_);
    })) {
}

inline DatabaseUpgrader::DatabaseUpgrader(SynchronisedDatabase& owner)
    : DatabaseLock(owner.db_)
    , lock_(owner.gate_.pass_exclusive([&] {
      return boost::upgrade_lock<boost::upgrade_mutex>(owner.mutex_);
    })) {
}

inline DatabaseWriter::DatabaseWriter(SynchronisedDatabase& owner)
    : DatabaseLock(owner.db_)
    , db_(&owner.db_)
    , lock_(owner.gate_.pass_exclusive([&] {
      return boost::unique_lock<boost::upgrade_mutex>(owner.mutex_);
    })) {
}
// A view of a SynchronisedDatabase, which the database changes as it
// changes, so it's only read under one of the database's locks.
class SynchronisedView {
 public:
  SynchronisedView() = default;
  SynchronisedView(SynchronisedView const&) = delete;
  SynchronisedView& operator=(SynchronisedView const&) = delete;

  View const& get(SynchronisedDatabase::Lock const& /*lock*/) const {
    return view_;
  }

  // Changes write what this reads, so a lock that keeps them out is needed.
  ViewChanges take_changes(SynchronisedDatabase::Lock const& /*lock*/) {
    return view_.take_changes();
  }

  // Puts view in place of the one held, which is returned rather than
  // destroyed, so this doesn't change the database and needs no lock.
  // Nothing else may be reading the view held at the time.
  View exchange(View view) {
    return std::exchange(view_, std::move(view));
  }

  // Destroys the view held, which changes the database.
  void reset(SynchronisedDatabase::Writer& /*writer*/) {
    view_ = View();
  }

 private:
  View view_;
};

inline View SynchronisedDatabase::make_refined_view(
    Upgrader&& upgrader,
    SynchronisedView const& from,
    ViewFilter filter) {
  PreparedView prepared = upgrader->prepare_refined_view(
      from.get(upgrader),
      std::move(filter));
  return upgrade(std::move(upgrader))->make_view(std::move(prepared));
}

} // namespace fsdb

#endif // FSDB_SYNCHRONISEDDATABASE_HPP
