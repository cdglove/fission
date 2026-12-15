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
#include "fsdb/SortRecords.hpp"

#include <algorithm>
#include <stdexcept>
#include <type_traits>
#include <vector>

#include <boost/throw_exception.hpp>

#include "daily/algorithm/ParallelSort.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/detail/Executor.hpp"

#include "PathSort.hpp"
#include "RecordCompare.hpp"
#include "RecordKeys.hpp"

namespace fsdb {

namespace {

template <typename Comparison>
void sort_records_by(Database const& db, Span<Record> records, detail::Executor& executor) {
  if constexpr(detail::kHasKey<Comparison>) {
    using Key = detail::KeyFor<Comparison>;
    Key key{db};
    detail::Rows const rows(db);
    auto keyed = detail::keyed_records(rows, key, Span<Record const>(records));
    daily::parallel_sort(
        executor,
        keyed.begin(),
        keyed.end(),
        detail::KeyOrder<Key>{key});
    std::transform(
        keyed.begin(),
        keyed.end(),
        records.begin(),
        [&rows](auto const& k) { return rows.record(k.row); });
  }
  else if constexpr(std::is_same_v<Comparison, RecordComparePath>) {
    detail::sort_by_path(db, records, executor);
  }
  else {
    daily::parallel_sort(executor, records.begin(), records.end(), Comparison{db});
  }
}

} // namespace

void detail::sort_records(
    Database const& db,
    Span<Record> records,
    RecordAttribute by,
    Executor& executor) {
  switch(by) {
    case RecordAttribute::Name:
      sort_records_by<RecordCompareName>(db, records, executor);
      return;
    case RecordAttribute::Path:
      sort_records_by<RecordComparePath>(db, records, executor);
      return;
    case RecordAttribute::Size:
      // It's common for the database to not have directory size, so we engage a
      // particular optimisation for that.
      if(!db.directory_columns().has_size()) {
        sort_records_by<RecordCompareFileSize>(db, records, executor);
        return;
      }
      sort_records_by<RecordCompareSize>(db, records, executor);
      return;
    case RecordAttribute::ModifiedDate:
      sort_records_by<RecordCompareModifiedDate>(db, records, executor);
      return;
    case RecordAttribute::CreatedDate:
      sort_records_by<RecordCompareCreatedDate>(db, records, executor);
      return;
    case RecordAttribute::AccessedDate:
      sort_records_by<RecordCompareAccessedDate>(db, records, executor);
      return;
    case RecordAttribute::None:
    case RecordAttribute::NumRecordAttributes:
      break;
  }

  BOOST_THROW_EXCEPTION(
      std::invalid_argument("Can't sort records by this attribute."));
}

void sort_records(Database const& db, Span<Record> records, RecordAttribute by) {
  detail::InlineExecutor executor;
  detail::sort_records(db, records, by, executor);
}

} // namespace fsdb
