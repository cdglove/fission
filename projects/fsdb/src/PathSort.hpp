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
#ifndef FSDB_PATHSORT_HPP
#define FSDB_PATHSORT_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include "fsdb/Record.hpp"
#include "fsdb/detail/Executor.hpp"

namespace fsdb {
class Database;
}

namespace fsdb::detail {

// Sorts records into the order RecordComparePath gives them, without comparing
// paths. The order is a depth first walk of the directory tree that visits
// each directory's children by name, so the records are grouped by parent,
// each group is sorted by name, and the groups are then read out by walking
// down from the root. No record's ancestors are looked up, so this is safe to
// run on several threads, and the groups are sorted on the executor.
//
// The records needn't include their ancestors. Directories that aren't among
// them still have their place in the walk but aren't written out.
void sort_by_path(Database const& db, Span<Record> records, Executor& executor);

} // namespace fsdb::detail

#endif // FSDB_PATHSORT_HPP
