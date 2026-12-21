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

#include <vector>

#include <boost/filesystem.hpp>
#include <boost/filesystem/fstream.hpp>

#include "TestPrinters.hpp"
#include "fission/ui/DatabaseUpdater.hpp"
#include "fission_daemon/Protocol.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/RecordCollector.hpp"
#include "fsdb/RecordMatch.hpp"

BOOST_AUTO_TEST_SUITE(DatabaseUpdaterSuite)

BOOST_AUTO_TEST_CASE(apply_change_create_file_and_directory) {
  fsdb::Database db(
      fsdb::DatabaseCreationInfo()
          .track_name_ordinal(true)
          .include_file_size(true)
          .include_file_modified(true));
  db.generate_ordinal(fsdb::RecordAttribute::Name);

  // Create directory
  fission_daemon::ChangeRecord dir_change;
  dir_change.change_type = fission_daemon::ChangeRecord::RecordChangeType::Create;
  dir_change.is_directory = true;
  dir_change.path = "/test_dir";
  fission::ui::apply_change(db, dir_change);

  // Root '/' plus '/test_dir'
  BOOST_CHECK_EQUAL(db.directory_count(), 2u);

  // Create file in directory
  fission_daemon::ChangeRecord file_change;
  file_change.change_type = fission_daemon::ChangeRecord::RecordChangeType::Create;
  file_change.is_directory = false;
  file_change.path = "/test_dir/file.txt";
  file_change.size = 1234;
  file_change.modified_date = 5678;
  fission::ui::apply_change(db, file_change);

  BOOST_CHECK_EQUAL(db.file_count(), 1u);
  BOOST_CHECK_EQUAL((*db.files().begin()).name(db), "file.txt");
  BOOST_CHECK_EQUAL((*db.files().begin()).size(db), 1234u);
}

BOOST_AUTO_TEST_CASE(apply_change_modify_file) {
  fsdb::Database db(
      fsdb::DatabaseCreationInfo().track_name_ordinal(true).include_file_size(true));
  db.generate_ordinal(fsdb::RecordAttribute::Name);

  fission_daemon::ChangeRecord file_change;
  file_change.change_type = fission_daemon::ChangeRecord::RecordChangeType::Create;
  file_change.is_directory = false;
  file_change.path = "/data.bin";
  file_change.size = 100;
  fission::ui::apply_change(db, file_change);

  BOOST_CHECK_EQUAL((*db.files().begin()).size(db), 100u);

  // Modify size
  fission_daemon::ChangeRecord mod_change;
  mod_change.change_type = fission_daemon::ChangeRecord::RecordChangeType::Modify;
  mod_change.is_directory = false;
  mod_change.path = "/data.bin";
  mod_change.size = 500;
  fission::ui::apply_change(db, mod_change);

  BOOST_CHECK_EQUAL((*db.files().begin()).size(db), 500u);
}

BOOST_AUTO_TEST_CASE(apply_change_rename_file) {
  fsdb::Database db(fsdb::DatabaseCreationInfo().track_name_ordinal(true));
  db.generate_ordinal(fsdb::RecordAttribute::Name);

  fission_daemon::ChangeRecord file_change;
  file_change.change_type = fission_daemon::ChangeRecord::RecordChangeType::Create;
  file_change.is_directory = false;
  file_change.path = "/original.txt";
  fission::ui::apply_change(db, file_change);

  BOOST_CHECK_EQUAL((*db.files().begin()).name(db), "original.txt");

  // Rename
  fission_daemon::ChangeRecord rename_change;
  rename_change.change_type = fission_daemon::ChangeRecord::RecordChangeType::Rename;
  rename_change.is_directory = false;
  rename_change.old_path = "/original.txt";
  rename_change.path = "/renamed.txt";
  fission::ui::apply_change(db, rename_change);

  BOOST_CHECK_EQUAL(db.file_count(), 1u);
  BOOST_CHECK_EQUAL((*db.files().begin()).name(db), "renamed.txt");
}

BOOST_AUTO_TEST_CASE(apply_change_delete_file_and_directory) {
  fsdb::Database db(fsdb::DatabaseCreationInfo().track_name_ordinal(true));
  db.generate_ordinal(fsdb::RecordAttribute::Name);

  fission_daemon::ChangeRecord dir_change;
  dir_change.change_type = fission_daemon::ChangeRecord::RecordChangeType::Create;
  dir_change.is_directory = true;
  dir_change.path = "/folder";
  fission::ui::apply_change(db, dir_change);

  fission_daemon::ChangeRecord file_change;
  file_change.change_type = fission_daemon::ChangeRecord::RecordChangeType::Create;
  file_change.is_directory = false;
  file_change.path = "/folder/doc.txt";
  fission::ui::apply_change(db, file_change);

  BOOST_CHECK_EQUAL(db.file_count(), 1u);
  // Root '/' plus '/folder'
  BOOST_CHECK_EQUAL(db.directory_count(), 2u);

  // Delete file
  fission_daemon::ChangeRecord del_file;
  del_file.change_type = fission_daemon::ChangeRecord::RecordChangeType::Delete;
  del_file.is_directory = false;
  del_file.path = "/folder/doc.txt";
  fission::ui::apply_change(db, del_file);

  BOOST_CHECK_EQUAL(db.file_count(), 0u);

  // Delete directory
  fission_daemon::ChangeRecord del_dir;
  del_dir.change_type = fission_daemon::ChangeRecord::RecordChangeType::Delete;
  del_dir.is_directory = true;
  del_dir.path = "/folder";
  fission::ui::apply_change(db, del_dir);

  // Root '/' remains
  BOOST_CHECK_EQUAL(db.directory_count(), 1u);
}

namespace {
// Stands in for the daemon, which reads directories in the real application.
// The tests can read the filesystem themselves.
void read_directory(fsdb::Path const& path, fsdb::Database& contents) {
  boost::system::error_code ec;
  if(!boost::filesystem::is_directory(path.string(), ec)) {
    return;
  }
  fsdb::BulkRecordAdder adder = contents.begin_bulk_add();
  fsdb::RecordCollector collector(adder);
  collector.collect_path(path);
  collector.commit();
}

void apply(
    fsdb::Database& db,
    fission_daemon::ChangeRecord::RecordChangeType type,
    bool is_directory,
    std::string path) {
  fission_daemon::ChangeRecord change;
  change.change_type = type;
  change.is_directory = is_directory;
  change.path = std::move(path);
  fission::ui::apply_change(db, change, nullptr, read_directory);
}
} // namespace

BOOST_AUTO_TEST_CASE(delete_directory_removes_its_contents) {
  using Type = fission_daemon::ChangeRecord::RecordChangeType;
  fsdb::Database db(
      fsdb::DatabaseCreationInfo().track_name_ordinal(true).include_file_size(true));
  db.generate_ordinal(fsdb::RecordAttribute::Name);

  apply(db, Type::Create, false, "/keep/a.txt");
  apply(db, Type::Create, false, "/doomed/b.txt");
  apply(db, Type::Create, false, "/doomed/inner/c.txt");
  apply(db, Type::Create, false, "/doomed/inner/deeper/d.txt");
  apply(db, Type::Create, true, "/doomed/empty");
  apply(db, Type::Create, false, "/zzz/e.txt");
  // Root, keep, doomed, inner, deeper, empty and zzz.
  BOOST_REQUIRE_EQUAL(db.directory_count(), 7u);
  BOOST_REQUIRE_EQUAL(db.file_count(), 5u);

  // Removing the parent first would leave the children pointing at whichever
  // directory took its place.
  apply(db, Type::Delete, true, "/doomed");

  BOOST_CHECK_EQUAL(db.directory_count(), 3u);
  BOOST_CHECK_EQUAL(db.file_count(), 2u);
  BOOST_CHECK_EQUAL(db.ordinal(fsdb::RecordAttribute::Path).size(), 5u);

  // Everything left is still reachable and the database is consistent.
  apply(db, Type::Delete, false, "/keep/a.txt");
  apply(db, Type::Delete, false, "/zzz/e.txt");
  BOOST_CHECK_EQUAL(db.file_count(), 0u);
  apply(db, Type::Delete, true, "/keep");
  apply(db, Type::Delete, true, "/zzz");
  BOOST_CHECK_EQUAL(db.directory_count(), 1u);
}

BOOST_AUTO_TEST_CASE(create_existing_file_updates_it) {
  using Type = fission_daemon::ChangeRecord::RecordChangeType;
  fsdb::Database db(
      fsdb::DatabaseCreationInfo().track_name_ordinal(true).include_file_size(true));
  db.generate_ordinal(fsdb::RecordAttribute::Name);

  fission_daemon::ChangeRecord change;
  change.change_type = Type::Create;
  change.path = "/data.bin";
  change.size = 10;
  fission::ui::apply_change(db, change);
  change.size = 20;
  fission::ui::apply_change(db, change);

  BOOST_REQUIRE_EQUAL(db.file_count(), 1u);
  BOOST_CHECK_EQUAL((*db.files().begin()).size(db), 20u);
}

BOOST_AUTO_TEST_CASE(new_directory_is_scanned) {
  using Type = fission_daemon::ChangeRecord::RecordChangeType;
  auto const temp = boost::filesystem::temp_directory_path() /
                    boost::filesystem::unique_path("fission-updater-%%%%-%%%%");
  boost::filesystem::create_directories(temp / "moved" / "sub");
  {
    boost::filesystem::ofstream(temp / "moved" / "a.txt") << "a";
  }
  {
    boost::filesystem::ofstream(temp / "moved" / "sub" / "b.txt") << "bb";
  }

  fsdb::Database db(
      fsdb::DatabaseCreationInfo().track_name_ordinal(true).include_file_size(true));
  db.generate_ordinal(fsdb::RecordAttribute::Name);

  // No events arrive for the contents of a directory moved into the tree.
  apply(db, Type::Create, true, (temp / "moved").string());
  BOOST_CHECK_EQUAL(db.file_count(), 2u);

  // Seeing it again doesn't duplicate anything.
  apply(db, Type::Create, true, (temp / "moved").string());
  apply(db, Type::Create, false, (temp / "moved" / "a.txt").string());
  BOOST_CHECK_EQUAL(db.file_count(), 2u);

  boost::filesystem::remove_all(temp);
}

BOOST_AUTO_TEST_CASE(new_directory_is_scanned_ahead_of_applying) {
  using Type = fission_daemon::ChangeRecord::RecordChangeType;
  auto const temp = boost::filesystem::temp_directory_path() /
                    boost::filesystem::unique_path("fission-updater-%%%%-%%%%");
  boost::filesystem::create_directories(temp / "moved" / "sub" / "deeper");
  {
    boost::filesystem::ofstream(temp / "moved" / "a.txt") << "a";
  }
  {
    boost::filesystem::ofstream(temp / "moved" / "sub" / "b.txt") << "bb";
  }
  {
    boost::filesystem::ofstream(temp / "moved" / "sub" / "deeper" / "c.txt")
        << "ccc";
  }

  fsdb::Database db(
      fsdb::DatabaseCreationInfo().track_name_ordinal(true).include_file_size(true));
  db.generate_ordinal(fsdb::RecordAttribute::Name);
  // Records already in the database give it different ids from the scan's.
  apply(db, Type::Create, false, (temp / "other" / "x.txt").string());
  auto const directories_before = db.directory_count();

  fission_daemon::ChangeRecord change;
  change.change_type = Type::Create;
  change.is_directory = true;
  change.path = (temp / "moved").string();
  auto scan = fission::ui::DirectoryScan::prepare(db, change);
  BOOST_REQUIRE(scan);
  scan->run(read_directory);
  BOOST_CHECK_EQUAL(db.file_count(), 1u);

  fission::ui::apply_change(db, change, &*scan);

  // moved, sub and deeper.
  BOOST_CHECK_EQUAL(db.directory_count(), directories_before + 3);
  BOOST_REQUIRE_EQUAL(db.file_count(), 4u);
  BOOST_CHECK_EQUAL(
      db.ordinal(fsdb::RecordAttribute::Name).size(),
      db.file_count() + db.directory_count());
  for(auto const& file : db.files()) {
    auto const path = file.path(db).string();
    auto const name = std::string(file.name(db));
    if(name == "c.txt") {
      // The database stores paths in fsdb's format, with '/' separators.
      BOOST_CHECK_EQUAL(
          path,
          (temp / "moved" / "sub" / "deeper" / "c.txt").generic_string());
      BOOST_CHECK_EQUAL(file.size(db), 3u);
    }
  }
  BOOST_CHECK(db.find_directory((temp / "moved").string()) != fsdb::Directory());

  // Once the directory is known there's nothing to scan.
  BOOST_CHECK(!fission::ui::DirectoryScan::prepare(db, change));

  boost::filesystem::remove_all(temp);
}

BOOST_AUTO_TEST_CASE(new_directory_is_read_by_the_reader_not_the_updater) {
  using Type = fission_daemon::ChangeRecord::RecordChangeType;
  auto const temp = boost::filesystem::temp_directory_path() /
                    boost::filesystem::unique_path("fission-updater-%%%%-%%%%");
  boost::filesystem::create_directories(temp / "moved");
  {
    boost::filesystem::ofstream(temp / "moved" / "a.txt") << "a";
  }

  fission_daemon::ChangeRecord change;
  change.change_type = Type::Create;
  change.is_directory = true;
  change.path = (temp / "moved").string();

  // Without a reader nothing reads the filesystem, so the directory is empty.
  {
    fsdb::Database db(fsdb::DatabaseCreationInfo().track_name_ordinal(true));
    db.generate_ordinal(fsdb::RecordAttribute::Name);
    fission::ui::apply_change(db, change);
    BOOST_CHECK(db.find_directory(change.path) != fsdb::Directory());
    BOOST_CHECK_EQUAL(db.file_count(), 0u);
  }

  // The reader is asked for the directory, and is the only thing that reads it.
  {
    fsdb::Database db(fsdb::DatabaseCreationInfo().track_name_ordinal(true));
    db.generate_ordinal(fsdb::RecordAttribute::Name);
    std::vector<std::string> asked;
    fission::ui::apply_change(
        db,
        change,
        nullptr,
        [&asked](fsdb::Path const& path, fsdb::Database&) {
          asked.push_back(path.string());
        });
    BOOST_REQUIRE_EQUAL(asked.size(), 1u);
    BOOST_CHECK_EQUAL(asked.front(), change.path);
    BOOST_CHECK_EQUAL(db.file_count(), 0u);
  }

  // A reader that fails, such as when the daemon isn't there, leaves the
  // directory empty rather than failing the change.
  {
    fsdb::Database db(fsdb::DatabaseCreationInfo().track_name_ordinal(true));
    db.generate_ordinal(fsdb::RecordAttribute::Name);
    BOOST_CHECK_NO_THROW(
        fission::ui::apply_change(
            db,
            change,
            nullptr,
            [](fsdb::Path const&, fsdb::Database&) {
              throw std::runtime_error("no daemon");
            }));
    BOOST_CHECK(db.find_directory(change.path) != fsdb::Directory());
    BOOST_CHECK_EQUAL(db.file_count(), 0u);
  }

  boost::filesystem::remove_all(temp);
}

BOOST_AUTO_TEST_CASE(reports_whether_database_changed) {
  using Type = fission_daemon::ChangeRecord::RecordChangeType;
  using fission::ui::apply_change;
  using fission::ui::apply_changes;
  using fission::ui::DatabaseChange;
  fsdb::Database db(
      fsdb::DatabaseCreationInfo().track_name_ordinal(true).include_file_size(true));
  db.generate_ordinal(fsdb::RecordAttribute::Name);

  fission_daemon::ChangeRecord change;
  change.change_type = Type::Create;
  change.path = "/dir/data.bin";
  change.size = 10;
  BOOST_TEST(apply_change(db, change) == DatabaseChange::Changed);
  // Same values again.
  BOOST_TEST(apply_change(db, change) == DatabaseChange::Unchanged);
  change.change_type = Type::Modify;
  BOOST_TEST(apply_change(db, change) == DatabaseChange::Unchanged);
  change.size = 20;
  BOOST_TEST(apply_change(db, change) == DatabaseChange::Changed);

  fission_daemon::ChangeRecord missing;
  missing.change_type = Type::Delete;
  missing.path = "/dir/missing.bin";
  fission_daemon::ChangeRecord missing_dir;
  missing_dir.change_type = Type::Delete;
  missing_dir.is_directory = true;
  missing_dir.path = "/elsewhere";
  std::vector<fission_daemon::ChangeRecord> noops{missing, missing_dir, change};
  BOOST_TEST(apply_changes(db, noops) == DatabaseChange::Unchanged);

  fission_daemon::ChangeRecord rename;
  rename.change_type = Type::Rename;
  rename.old_path = "/dir/data.bin";
  rename.path = "/dir/renamed.bin";
  noops.push_back(rename);
  BOOST_TEST(apply_changes(db, noops) == DatabaseChange::Changed);
}

BOOST_AUTO_TEST_CASE(values_the_daemon_could_not_read) {
  using Type = fission_daemon::ChangeRecord::RecordChangeType;
  using fission::ui::apply_change;
  using fission::ui::DatabaseChange;
  fsdb::Database db(
      fsdb::DatabaseCreationInfo()
          .include_file_size(true)
          .include_file_modified(true)
          .include_directory_size(true)
          .include_directory_modified(true));

  // A new file needs a value for every column, so zero stands in. Its
  // directory is added with zeros too, since nothing was read for it.
  fission_daemon::ChangeRecord socket;
  socket.change_type = Type::Create;
  socket.path = "/run/daemon.sock";
  socket.modified_date = 1000;
  apply_change(db, socket);
  fsdb::File const file = db.find_file("/run/daemon.sock");
  BOOST_REQUIRE(file != fsdb::File());
  BOOST_CHECK_EQUAL(file.size(db), 0u);
  BOOST_CHECK_EQUAL(file.modified(db), 1000);
  fsdb::Directory const dir = db.find_directory("/run");
  BOOST_REQUIRE(dir != fsdb::Directory());
  BOOST_CHECK_EQUAL(dir.modified(db), 0);

  // An update leaves what the database has for anything unread.
  fission_daemon::ChangeRecord resized;
  resized.change_type = Type::Modify;
  resized.path = "/run/daemon.sock";
  resized.size = 42;
  BOOST_TEST(apply_change(db, resized) == DatabaseChange::Changed);
  fission_daemon::ChangeRecord unread;
  unread.change_type = Type::Modify;
  unread.path = "/run/daemon.sock";
  BOOST_TEST(apply_change(db, unread) == DatabaseChange::Unchanged);
  BOOST_CHECK_EQUAL(file.size(db), 42u);
  BOOST_CHECK_EQUAL(file.modified(db), 1000);

  // A directory's size comes from its contents, not from the change.
  auto const dir_size = dir.size(db);
  fission_daemon::ChangeRecord dir_change;
  dir_change.change_type = Type::Modify;
  dir_change.is_directory = true;
  dir_change.path = "/run";
  dir_change.size = 123456;
  dir_change.modified_date = 2000;
  apply_change(db, dir_change);
  BOOST_CHECK_EQUAL(dir.size(db), dir_size);
  BOOST_CHECK_EQUAL(dir.modified(db), 2000);
}

BOOST_AUTO_TEST_CASE(rename_over_existing_file_does_not_duplicate) {
  using Type = fission_daemon::ChangeRecord::RecordChangeType;
  using fission::ui::apply_change;
  using fission::ui::DatabaseChange;
  fsdb::Database db(
      fsdb::DatabaseCreationInfo()
          .track_name_ordinal(true)
          .include_file_size(true)
          .include_file_modified(true));

  // Initial file at /app/fission.db.
  fission_daemon::ChangeRecord create;
  create.change_type = Type::Create;
  create.path = "/app/fission.db";
  create.size = 100;
  create.modified_date = 1000;
  BOOST_TEST(apply_change(db, create) == DatabaseChange::Changed);
  BOOST_CHECK_EQUAL(db.file_count(), 1u);

  // Atomic save where the temp file was never added to the database:
  // rename /app/fission.db.tmp -> /app/fission.db must update, not duplicate.
  fission_daemon::ChangeRecord atomic_save;
  atomic_save.change_type = Type::Rename;
  atomic_save.old_path = "/app/fission.db.tmp";
  atomic_save.path = "/app/fission.db";
  atomic_save.size = 200;
  atomic_save.modified_date = 2000;
  BOOST_TEST(apply_change(db, atomic_save) == DatabaseChange::Changed);
  BOOST_CHECK_EQUAL(db.file_count(), 1u);
  fsdb::File const updated = db.find_file("/app/fission.db");
  BOOST_REQUIRE(updated != fsdb::File());
  BOOST_CHECK_EQUAL(updated.size(db), 200u);
  BOOST_CHECK_EQUAL(updated.modified(db), 2000);

  // Atomic save where the temp file WAS already in the database:
  // rename /app/fission.db.tmp -> /app/fission.db must remove the old target.
  fission_daemon::ChangeRecord create_tmp;
  create_tmp.change_type = Type::Create;
  create_tmp.path = "/app/fission.db.tmp";
  create_tmp.size = 250;
  create_tmp.modified_date = 2500;
  BOOST_TEST(apply_change(db, create_tmp) == DatabaseChange::Changed);
  BOOST_CHECK_EQUAL(db.file_count(), 2u);

  fission_daemon::ChangeRecord replace;
  replace.change_type = Type::Rename;
  replace.old_path = "/app/fission.db.tmp";
  replace.path = "/app/fission.db";
  replace.size = 300;
  replace.modified_date = 3000;
  BOOST_TEST(apply_change(db, replace) == DatabaseChange::Changed);
  BOOST_CHECK_EQUAL(db.file_count(), 1u);
  BOOST_CHECK(db.find_file("/app/fission.db.tmp") == fsdb::File());
  fsdb::File const replaced = db.find_file("/app/fission.db");
  BOOST_REQUIRE(replaced != fsdb::File());
  BOOST_CHECK_EQUAL(replaced.size(db), 300u);
  BOOST_CHECK_EQUAL(replaced.modified(db), 3000);
}

BOOST_AUTO_TEST_CASE(rename_over_existing_directory_does_not_duplicate) {
  using Type = fission_daemon::ChangeRecord::RecordChangeType;
  using fission::ui::apply_change;
  using fission::ui::DatabaseChange;
  fsdb::Database db(fsdb::DatabaseCreationInfo().track_name_ordinal(true));

  fission_daemon::ChangeRecord create_a;
  create_a.change_type = Type::Create;
  create_a.is_directory = true;
  create_a.path = "/root/a";
  apply_change(db, create_a);

  fission_daemon::ChangeRecord create_b;
  create_b.change_type = Type::Create;
  create_b.is_directory = true;
  create_b.path = "/root/b";
  apply_change(db, create_b);

  auto const dirs_before = db.directory_count();

  fission_daemon::ChangeRecord replace_dir;
  replace_dir.change_type = Type::Rename;
  replace_dir.is_directory = true;
  replace_dir.old_path = "/root/a";
  replace_dir.path = "/root/b";
  BOOST_TEST(apply_change(db, replace_dir) == DatabaseChange::Changed);
  BOOST_CHECK_EQUAL(db.directory_count(), dirs_before - 1);
  BOOST_CHECK(db.find_directory("/root/a") == fsdb::Directory());
  BOOST_CHECK(db.find_directory("/root/b") != fsdb::Directory());
}

BOOST_AUTO_TEST_CASE(file_and_directory_kind_replacements) {
  using Type = fission_daemon::ChangeRecord::RecordChangeType;
  using fission::ui::apply_change;
  using fission::ui::DatabaseChange;
  fsdb::Database db(
      fsdb::DatabaseCreationInfo()
          .track_name_ordinal(true)
          .include_file_size(true)
          .include_directory_modified(true));

  // Create directory /root/entry with a child, then replace it with a file.
  fission_daemon::ChangeRecord create_child;
  create_child.change_type = Type::Create;
  create_child.path = "/root/entry/child.txt";
  create_child.size = 10;
  apply_change(db, create_child);
  BOOST_REQUIRE(db.find_directory("/root/entry") != fsdb::Directory());
  BOOST_CHECK_EQUAL(db.file_count(), 1u);

  fission_daemon::ChangeRecord file_replaces_dir;
  file_replaces_dir.change_type = Type::Create;
  file_replaces_dir.path = "/root/entry";
  file_replaces_dir.size = 42;
  BOOST_TEST(apply_change(db, file_replaces_dir) == DatabaseChange::Changed);
  BOOST_CHECK(db.find_directory("/root/entry") == fsdb::Directory());
  BOOST_REQUIRE(db.find_file("/root/entry") != fsdb::File());
  BOOST_CHECK_EQUAL(db.file_count(), 1u);

  // Now replace that file with a directory (with timestamps) by creating a
  // directory at the same path.
  fission_daemon::ChangeRecord dir_replaces_file;
  dir_replaces_file.change_type = Type::Create;
  dir_replaces_file.is_directory = true;
  dir_replaces_file.path = "/root/entry";
  dir_replaces_file.modified_date = 5000;
  BOOST_TEST(apply_change(db, dir_replaces_file) == DatabaseChange::Changed);
  BOOST_CHECK(db.find_file("/root/entry") == fsdb::File());
  fsdb::Directory const entry_dir = db.find_directory("/root/entry");
  BOOST_REQUIRE(entry_dir != fsdb::Directory());
  BOOST_CHECK_EQUAL(entry_dir.modified(db), 5000);
  BOOST_CHECK_EQUAL(db.file_count(), 0u);

  // Delete with the wrong is_directory flag still removes the record.
  fission_daemon::ChangeRecord wrong_kind_delete;
  wrong_kind_delete.change_type = Type::Delete;
  wrong_kind_delete.is_directory = false;
  wrong_kind_delete.path = "/root/entry";
  BOOST_TEST(apply_change(db, wrong_kind_delete) == DatabaseChange::Changed);
  BOOST_CHECK(db.find_record("/root/entry") == fsdb::Record());
}

BOOST_AUTO_TEST_CASE(directory_relocate_with_intermediate_collisions_and_self_move) {
  using Type = fission_daemon::ChangeRecord::RecordChangeType;
  using fission::ui::apply_change;
  using fission::ui::DatabaseChange;
  fsdb::Database db(fsdb::DatabaseCreationInfo().track_name_ordinal(true));

  // Set up /a/foo/inner.txt, /a/bar, and /b/foo so both intermediate paths
  // exist when renaming /a/foo -> /b/bar.
  fission_daemon::ChangeRecord c1;
  c1.change_type = Type::Create;
  c1.path = "/a/foo/inner.txt";
  apply_change(db, c1);

  fission_daemon::ChangeRecord c2;
  c2.change_type = Type::Create;
  c2.is_directory = true;
  c2.path = "/a/bar";
  apply_change(db, c2);

  fission_daemon::ChangeRecord c3;
  c3.change_type = Type::Create;
  c3.is_directory = true;
  c3.path = "/b/foo";
  apply_change(db, c3);

  fission_daemon::ChangeRecord relocate;
  relocate.change_type = Type::Rename;
  relocate.is_directory = true;
  relocate.old_path = "/a/foo";
  relocate.path = "/b/bar";
  BOOST_TEST(apply_change(db, relocate) == DatabaseChange::Changed);
  BOOST_CHECK(db.find_directory("/a/foo") == fsdb::Directory());
  BOOST_CHECK(db.find_directory("/b/bar") != fsdb::Directory());
  BOOST_CHECK(db.find_file("/b/bar/inner.txt") != fsdb::File());
  BOOST_CHECK(db.find_directory("/a/bar") != fsdb::Directory());
  BOOST_CHECK(db.find_directory("/b/foo") != fsdb::Directory());

  // Moving a directory into itself is ignored rather than asserting/cycling.
  fission_daemon::ChangeRecord self_move;
  self_move.change_type = Type::Rename;
  self_move.is_directory = true;
  self_move.old_path = "/b/bar";
  self_move.path = "/b/bar/sub";
  apply_change(db, self_move);
  BOOST_CHECK(db.find_directory("/b/bar") != fsdb::Directory());
  BOOST_CHECK(db.find_file("/b/bar/inner.txt") != fsdb::File());
}

BOOST_AUTO_TEST_SUITE_END()
