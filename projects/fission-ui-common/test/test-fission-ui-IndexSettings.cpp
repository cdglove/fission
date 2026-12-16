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

#include "fission/ui/IndexSettings.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Ordinal.hpp"

using fission::ui::IndexSettings;
using fsdb::RecordAttribute;

BOOST_AUTO_TEST_SUITE(index_settings_rules)

BOOST_AUTO_TEST_CASE(defaults_store_file_sizes_only) {
  IndexSettings const s;
  fsdb::Database const db(s.creation_info());
  BOOST_TEST(db.file_columns().has_size());
  BOOST_TEST(!db.directory_columns().has_size());
  BOOST_TEST(!db.file_columns().has_modified());
  BOOST_TEST(!db.directory_columns().has_modified());
  BOOST_TEST(s.columns_match(db));
  BOOST_TEST(s.fast_sorts_match(db));
}

BOOST_AUTO_TEST_CASE(fast_sorts_need_their_attribute) {
  IndexSettings s;
  s.file_size = false;
  s.fast_size_sort = true;
  s.fast_accessed_sort = true;
  auto const n = s.normalised();
  BOOST_TEST(n.file_size);
  BOOST_TEST(!n.directory_size);
  BOOST_TEST(n.accessed_date);
  BOOST_TEST(!n.created_date);
}

BOOST_AUTO_TEST_CASE(directory_sizes_need_file_sizes) {
  IndexSettings s;
  s.file_size = false;
  s.directory_size = true;
  BOOST_TEST(s.normalised().file_size);
}

BOOST_AUTO_TEST_CASE(fast_size_sort_does_not_need_directory_sizes) {
  IndexSettings s;
  s.fast_size_sort = true;
  fsdb::Database const db(s.creation_info());
  BOOST_TEST(db.file_columns().has_size());
  BOOST_TEST(!db.directory_columns().has_size());
  BOOST_TEST(db.ordinal(RecordAttribute::Size).active());
  BOOST_TEST(s.columns_match(db));
  BOOST_TEST(s.fast_sorts_match(db));
}

BOOST_AUTO_TEST_CASE(creation_info_has_every_setting) {
  IndexSettings s;
  s.directory_size = true;
  s.modified_date = true;
  s.created_date = true;
  s.accessed_date = true;
  for(RecordAttribute const a : fission::ui::kFastSortAttributes) {
    s.set_fast_sort(a, true);
  }
  fsdb::Database const db(s.creation_info());
  BOOST_TEST(db.file_columns().has_size());
  BOOST_TEST(db.directory_columns().has_size());
  BOOST_TEST(db.file_columns().has_created());
  BOOST_TEST(db.directory_columns().has_created());
  BOOST_TEST(db.file_columns().has_accessed());
  BOOST_TEST(db.directory_columns().has_accessed());
  for(RecordAttribute const a : fission::ui::kFastSortAttributes) {
    BOOST_TEST(db.ordinal(a).active());
  }
  BOOST_TEST(s.columns_match(db));
  BOOST_TEST(s.fast_sorts_match(db));
}

BOOST_AUTO_TEST_CASE(mismatches_are_found) {
  IndexSettings s;
  s.modified_date = true;
  fsdb::Database const plain(IndexSettings().creation_info());
  BOOST_TEST(!s.columns_match(plain));

  IndexSettings sorted;
  sorted.fast_name_sort = true;
  BOOST_TEST(sorted.columns_match(plain));
  BOOST_TEST(!sorted.fast_sorts_match(plain));
}

BOOST_AUTO_TEST_CASE(columns_within_allows_removing_only) {
  IndexSettings full;
  full.directory_size = true;
  full.modified_date = true;
  full.created_date = true;
  fsdb::Database const db(full.creation_info());

  IndexSettings fewer;
  fewer.file_size = true;
  fewer.created_date = true;
  BOOST_TEST(fewer.columns_within(db));
  BOOST_TEST(!fewer.columns_match(db));
  BOOST_TEST(full.columns_within(db));

  IndexSettings more = fewer;
  more.accessed_date = true;
  BOOST_TEST(!more.columns_within(db));

  // A database with dates for only one table doesn't have them.
  fsdb::Database const files_only(
      fsdb::DatabaseCreationInfo().include_file_size(true).include_file_modified(
          true));
  IndexSettings dated;
  dated.modified_date = true;
  BOOST_TEST(!dated.columns_within(files_only));
}

BOOST_AUTO_TEST_CASE(unwanted_columns_are_removed_with_their_ordinals) {
  IndexSettings full;
  full.directory_size = true;
  full.modified_date = true;
  full.accessed_date = true;
  full.fast_size_sort = true;
  full.fast_modified_sort = true;
  fsdb::Database db(full.creation_info());

  IndexSettings fewer;
  fewer.accessed_date = true;
  fewer.remove_unwanted_columns(db);
  BOOST_TEST(db.file_columns().has_size());
  BOOST_TEST(!db.directory_columns().has_size());
  BOOST_TEST(!db.file_columns().has_modified());
  BOOST_TEST(!db.directory_columns().has_modified());
  BOOST_TEST(db.file_columns().has_accessed());
  BOOST_TEST(db.directory_columns().has_accessed());
  BOOST_TEST(!db.ordinal(RecordAttribute::Size).active());
  BOOST_TEST(!db.ordinal(RecordAttribute::ModifiedDate).active());
  BOOST_TEST(fewer.columns_match(db));
  BOOST_TEST(fewer.fast_sorts_match(db));
}

BOOST_AUTO_TEST_CASE(table_columns_follow_the_settings) {
  IndexSettings s;
  s.fast_size_sort = true;
  s.accessed_date = true;
  BOOST_TEST(
      (s.file_columns() == (fsdb::Columns::Size | fsdb::Columns::AccessedDate)));
  BOOST_TEST((s.directory_columns() == fsdb::Columns::AccessedDate));
  s.directory_size = true;
  BOOST_TEST((s.directory_columns() == s.file_columns()));
}

BOOST_AUTO_TEST_CASE(memory_counts_each_column_and_fast_sort) {
  IndexSettings s;
  s.file_size = false;
  BOOST_TEST(s.memory_bytes(100, 10) == 0u);
  s.file_size = true;
  BOOST_TEST(s.memory_bytes(100, 10) == 800u);
  s.directory_size = true;
  BOOST_TEST(s.memory_bytes(100, 10) == 880u);
  s.modified_date = true;
  BOOST_TEST(s.memory_bytes(100, 10) == 880u + 880u);
  s.fast_name_sort = true;
  BOOST_TEST(s.memory_bytes(100, 10) == 1760u + 440u);
  // 12 bytes per record for a fast date sort, with the date.
  IndexSettings dated;
  dated.file_size = false;
  dated.fast_created_sort = true;
  BOOST_TEST(dated.memory_bytes(100, 10) == std::uint64_t{12} * 110u);
}

BOOST_AUTO_TEST_SUITE_END()
