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
#ifndef FSDB_PATHSTAT_HPP
#define FSDB_PATHSTAT_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <array>
#include <cstddef>
#include <cstdint>
#include <ctime>

#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"

namespace fsdb {
// Which attributes PathStat reads.
class PathStatOptions {
 public:
  PathStatOptions() = default;
  PathStatOptions& size(bool on) {
    size_ = on;
    return *this;
  }
  PathStatOptions& modified_date(bool on) {
    modified_ = on;
    return *this;
  }
  PathStatOptions& created_date(bool on) {
    created_ = on;
    return *this;
  }
  PathStatOptions& accessed_date(bool on) {
    accessed_ = on;
    return *this;
  }

  bool size() const {
    return size_;
  }
  bool modified_date() const {
    return modified_;
  }
  bool created_date() const {
    return created_;
  }
  bool accessed_date() const {
    return accessed_;
  }

 private:
  bool size_ = false;
  bool modified_ = false;
  bool created_ = false;
  bool accessed_ = false;
};
} // namespace fsdb

namespace fsdb {

// Reads the attributes of paths that aren't in a database, or whose
// attributes the database doesn't store. Attributes it can't read, such as
// those of a path that no longer exists, are left out of the result.
class PathStat {
 public:
  explicit PathStat(PathStatOptions const& options);
  ~PathStat();
  RecordProperties stat(Path const& p) const;

 private:
  struct Storage;
  Storage* get_storage() {
    return reinterpret_cast<Storage*>(&storage_);
  }
  Storage const* get_storage() const {
    return reinterpret_cast<Storage const*>(&storage_);
  }
  alignas(8) std::array<std::byte, 16> storage_;
};

} // namespace fsdb
#endif // FSDB_FASTSTAT_HPP