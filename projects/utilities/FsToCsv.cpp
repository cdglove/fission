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
#include <fstream>
#include <iostream>
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/RecordCollector.hpp"

fsdb::Database create_full_featured_db() {
  fsdb::DatabaseCreationInfo info;
  info.include_file_size(true)
      .include_file_accessed(true)
      .include_file_modified(true)
      .include_file_created(true)
      .include_directory_size(false)
      .include_directory_accessed(true)
      .include_directory_modified(true)
      .include_directory_created(true);
  fsdb::Database db(info);
  return db;
}

void db_to_csv(std::ostream& out, fsdb::Database const& db) {
  for(fsdb::Record record : db.ordinal(fsdb::RecordAttribute::Path)) {
    out << record.path(db).native_string() << "," << record.size(db) << ","
        << record.modified(db) << "," << record.accessed(db) << ","
        << record.created(db) << "\n";
  }
}

void load_and_write_win32_db() {
  fsdb::Database db = create_full_featured_db();
  std::cout << "Reading filesystem by Win32" << std::endl;
  fsdb::BulkRecordAdder adder = db.begin_bulk_add();
  fsdb::RecordCollector collector(adder);
  collector.collect_path("C:\\");
  collector.commit();
  std::cout << "Sorting by path" << std::endl;
  db.generate_ordinal(fsdb::RecordAttribute::Path);
  std::ofstream out("win32-db.csv");
  std::cout << "Writing to CSV" << std::endl;
  db_to_csv(out, db);
}

int main() {
  load_and_write_win32_db();
  return 0;
}