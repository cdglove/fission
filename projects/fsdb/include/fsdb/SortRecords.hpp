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
#ifndef FSDB_SORTRECORDS_HPP
#define FSDB_SORTRECORDS_HPP
#pragma once

#include "fsdb/Config.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/detail/Executor.hpp"

namespace fsdb {

class Database;

namespace detail {
// The work of sort_records, with the executor's type erased.
void sort_records(
    Database const& db,
    Span<Record> records,
    RecordAttribute by,
    Executor& executor);
} // namespace detail

// Sorts records by the given attribute. The work is split into tasks for the
// executor, which is anything with submit(std::function<void()>), and the
// calling thread takes part. Throws std::invalid_argument if the attribute
// isn't one records can be sorted by.
template <typename Executor>
void sort_records(
    Database const& db,
    Span<Record> records,
    RecordAttribute by,
    Executor& executor) {
  detail::ExecutorAdapter<Executor> adapter(executor);
  detail::sort_records(db, records, by, adapter);
}

// As above, on the calling thread.
void sort_records(Database const& db, Span<Record> records, RecordAttribute by);

} // namespace fsdb

#endif // FSDB_SORTRECORDS_HPP
