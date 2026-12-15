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
// Included at the end of RecordCompare.hpp.
#include "Ancestry.hpp"
#include "fsdb/Database.hpp"

namespace fsdb {

inline bool RecordCompareName::operator()(Record a, Record b) const {
  auto va = a.name(db());
  auto vb = b.name(db());
  bool swapped = false;
  if(va.length() > vb.length()) {
    swapped = true;
    std::swap(va, vb);
  }

  for(std::size_t i = 0; i < va.size(); ++i) {
    auto const ca = detail::fold_case(va[i]);
    auto const cb = detail::fold_case(vb[i]);
    if(ca == cb) {
      continue;
    }

    return swapped ? cb < ca : ca < cb;
  }

  // If the strings are the same, compare on length.
  return swapped ? vb.length() < va.length() : va.length() < vb.length();
}

inline RecordOrdering RecordCompareName::compare(Record a, Record b) const {
  auto const va = a.name(db());
  auto const vb = b.name(db());
  auto const count = std::min(va.size(), vb.size());
  for(std::size_t i = 0; i < count; ++i) {
    auto ca = detail::fold_case(va[i]);
    auto cb = detail::fold_case(vb[i]);
    if(ca != cb) {
      return ca < cb ? RecordOrdering::less : RecordOrdering::greater;
    }
  }

  // If the strings are the same, compare on length.
  return va.length() <=> vb.length();
}

inline bool RecordComparePath::operator()(Record a, Record b) const {
  Database const& db = this->db();
  // Siblings are ordered by name. This is the common case, so it's checked
  // before walking anywhere.
  Directory const parent_a = a.parent(db);
  Directory const parent_b = b.parent(db);
  if(parent_a == parent_b) {
    return a.name(db) < b.name(db);
  }

  // Bring the deeper record up to the depth of the other. If that reaches the
  // other record, it's an ancestor, and an ancestor comes first.
  Record x = a;
  Record y = b;
  std::size_t depth_x = detail::depth(db, x);
  std::size_t depth_y = detail::depth(db, y);
  for(; depth_x > depth_y; --depth_x) {
    x = x.parent(db);
  }
  for(; depth_y > depth_x; --depth_y) {
    y = y.parent(db);
  }
  if(x == y) {
    // a comes first if it's b's ancestor: a wasn't lifted, and b was.
    return x == a && y != b;
  }

  // Walk up together to the children of the closest common ancestor. Siblings
  // never share a name, so their names decide the order.
  while(x.parent(db) != y.parent(db)) {
    x = x.parent(db);
    y = y.parent(db);
  }
  return x.name(db) < y.name(db);
}

inline bool RecordCompareSize::operator()(Record a, Record b) const {
  return compare(a, b) < 0;
}

inline RecordOrdering RecordCompareSize::compare(Record a, Record b) const {
  BOOST_ASSERT(db().file_columns().has_size());
  if((!db().directory_columns().has_size()) && (a.is_directory() || b.is_directory()))
  // Directory is considered less than file w/ size, and directories are
  // equivalent to each other.
  {
    return b.is_directory() <=> a.is_directory();
  }

  return a.size(db()) <=> b.size(db());
}

inline bool RecordCompareFileSize::operator()(Record a, Record b) const {
  BOOST_ASSERT(db().file_columns().has_size());
  File const fa = a.as_file();
  File const fb = b.as_file();
  if(fa && fb) {
    return fa.size(db()) < fb.size(db());
  }
  // Directory is considered less than file w/ size.
  return static_cast<bool>(fb);
}

inline bool RecordCompareModifiedDate::operator()(Record a, Record b) const {
  return a.modified(db()) < b.modified(db());
}

inline RecordOrdering RecordCompareModifiedDate::compare(Record a, Record b) const {
  return a.modified(db()) <=> b.modified(db());
}

inline bool RecordCompareCreatedDate::operator()(Record a, Record b) const {
  return a.created(db()) < b.created(db());
}

inline RecordOrdering RecordCompareCreatedDate::compare(Record a, Record b) const {
  return a.created(db()) <=> b.created(db());
}

inline bool RecordCompareAccessedDate::operator()(Record a, Record b) const {
  return a.accessed(db()) < b.accessed(db());
}

inline RecordOrdering RecordCompareAccessedDate::compare(Record a, Record b) const {
  return a.accessed(db()) <=> b.accessed(db());
}

} // namespace fsdb
