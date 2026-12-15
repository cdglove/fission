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
#ifndef FSDB_PATHSTRING_HPP
#define FSDB_PATHSTRING_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <string>

#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"

namespace fsdb::detail {

// Replaces out with the record's path, as Record::path makes it. Reusing out
// saves allocating a string for each of many records.
void assign_path(Database const& db, Record rec, std::string& out);

} // namespace fsdb::detail

#endif // FSDB_PATHSTRING_HPP
