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
#ifndef FSDB_ANCESTRY_HPP
#define FSDB_ANCESTRY_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <cstddef>
#include <cstdint>

#include "Access.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"

// Inline versions of fsdb::is_ancestor_of and fsdb::depth for the library's
// own hot paths: comparing paths, and searching for where a directory's
// descendants end.
namespace fsdb::detail {

// Whether the directory is somewhere above rec, so that it reads "is
// ancestor an ancestor of rec". The root is an ancestor of everything, and
// nothing is an ancestor of itself.
inline bool is_ancestor_of(Database const& db, Directory ancestor, Record rec) {
  if(ancestor == db.root()) {
    return true;
  }
  // A loop over slots rather than ancestors(), which measured 6-10% slower
  // when finding descendants (fsdb_find_descendants_large), which calls this
  // on every probe.
  auto const& directories = Access::directories(db);
  std::uint32_t const target = Access::slot(ancestor);
  // Breaking out with a flag, rather than returning from inside the loop,
  // keeps finding the target and reaching the root as separate exits. With a
  // return, clang merges them into one branch and tells them apart with a
  // second, which is the answer itself and so is mispredicted half the time
  // when searching. That measured 50% slower per probe.
  bool found = false;
  // The root's parent is null, slot 0, so the walk stops at either.
  for(std::uint32_t parent = Access::slot(rec.parent(db));
      parent > Access::kRootSlot;
      parent = Access::slot(directories.parent(parent))) {
    if(parent == target) {
      found = true;
      break;
    }
  }
  return found;
}

// The number of directories above rec, so a record in the root has depth 0.
inline std::size_t depth(Database const& db, Record rec) {
  // A loop over slots rather than ancestors(), which measured 6-10% slower
  // when finding descendants (fsdb_find_descendants_large). This is on the
  // path ordinal's comparison, so it's hot.
  auto const& directories = Access::directories(db);
  std::size_t result = 0;
  // The root's parent is null, slot 0, so the walk stops at either.
  for(std::uint32_t parent = Access::slot(rec.parent(db));
      parent > Access::kRootSlot;
      parent = Access::slot(directories.parent(parent))) {
    ++result;
  }
  return result;
}

} // namespace fsdb::detail

#endif // FSDB_ANCESTRY_HPP
