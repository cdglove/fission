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
#ifndef FSDB_ALGORITHM_HPP
#define FSDB_ALGORITHM_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include "fsdb/Database.hpp"
#include "fsdb/HandleMap.hpp"
#include "fsdb/NameMap.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordMatch.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

namespace fsdb {

// Whether the directory is somewhere above rec, so that it reads "is
// ancestor an ancestor of rec". The root is an ancestor of everything, and
// nothing is an ancestor of itself.
bool is_ancestor_of(Database const& db, Directory ancestor, Record rec);

// The number of directories above rec, so a record in the root has depth 0.
std::size_t depth(Database const& db, Record rec);

// The directories above a record, from its parent up. The root isn't
// included. Each step looks up the parent, so the range holds nothing but the
// database and a directory, and it can stop anywhere: with break, or with
// algorithms such as std::find_if and std::mismatch.
class AncestorRange {
 public:
  class iterator {
   public:
    // The references are values, so it's only a forward iterator in the
    // C++20 sense, the same as std::views::iota.
    using iterator_concept = std::forward_iterator_tag;
    using iterator_category = std::input_iterator_tag;
    using value_type = Directory;
    using reference = Directory;
    using difference_type = std::ptrdiff_t;

    iterator() = default;

    Directory operator*() const {
      return directory_;
    }

    iterator& operator++() {
      directory_ = directory_.parent(*db_);
      return *this;
    }

    iterator operator++(int) {
      iterator result = *this;
      ++*this;
      return result;
    }

    friend bool operator==(iterator const& a, iterator const& b) {
      return a.directory_ == b.directory_;
    }

   private:
    friend class AncestorRange;
    iterator(Database const* db, Directory directory)
        : db_(db)
        , directory_(directory) {
    }

    Database const* db_ = nullptr;
    Directory directory_;
  };

  AncestorRange(Database const& db, Record rec)
      : db_(&db)
      , first_(rec.parent(db) ? rec.parent(db) : db.root()) {
  }

  iterator begin() const {
    return {db_, first_};
  }

  iterator end() const {
    return {db_, db_->root()};
  }

  bool empty() const {
    return begin() == end();
  }

 private:
  Database const* db_;
  Directory first_;
};

// The directories above rec, as an AncestorRange.
inline AncestorRange ancestors(Database const& db, Record rec) {
  return {db, rec};
}

namespace detail {
// A match on names alone goes through each distinct name once, then picks
// out the records by name, which is much less matching when names repeat. On
// one home directory it was 5-7 times faster. That's only less work when the
// records outnumber the names, which a whole table does but a small range,
// such as earlier results, may not.
template <typename Range, typename Match, typename OutputIterator>
void find_impl(Database const& db, Range&& records, Match&& match, OutputIterator out) {
  if constexpr(NameMatch<std::remove_cvref_t<Match>> && std::ranges::sized_range<Range>) {
    if(std::ranges::size(records) >= db.name_count()) {
      NameMap<char> const hits(db, [&match](StringView name) -> char {
        return match.matches_name(name);
      });
      for(auto r : records) {
        if(hits[r]) {
          *out++ = r;
        }
      }
      return;
    }
  }
  for(auto r : records) {
    if(match(db, r)) {
      *out++ = r;
    }
  }
}

// Which records have paths where every term matches the name of the record
// or one of the directories above it.
struct PathMatches {
  using Flags = std::uint16_t;

  explicit PathMatches(Database const& db)
      : directories(db, 0)
      , files(db, 0) {
  }

  bool matches(File file) const {
    return files[file] != 0;
  }

  bool matches(Directory directory) const {
    return directories[directory] == full;
  }

  bool matches(Record rec) const {
    if(Directory directory = rec.as_directory()) {
      return matches(directory);
    }
    return matches(rec.as_file());
  }

  // The terms matched by each directory's path.
  DirectoryMap<Flags> directories;
  FileMap<char> files;
  Flags full = 0;
};

// Works out which records' paths match every term, visiting each directory
// once. At most 16 terms.
template <typename Match>
PathMatches match_paths(Database const& db, Match&& match) {
  FSDB_PROFILE_NODE(find_paths_impl);
  BOOST_ASSERT(match.size() <= 16);
  auto term_count = std::min(static_cast<int>(match.size()), 16);

  using match_flag_t = PathMatches::Flags;
  // clang-format off
  std::array<match_flag_t, 16> constexpr kMatchFlags{
      1 << 0, 1 << 1, 1 << 2,  1 << 3,  1 << 4,  1 << 5,  1 << 6,  1 << 7,
      1 << 8, 1 << 9, 1 << 10, 1 << 11, 1 << 12, 1 << 13, 1 << 14, 1 << 15};
  // clang-format on
  match_flag_t const full_match = (1 << term_count) - 1;

  PathMatches result(db);
  result.full = full_match;
  DirectoryMap<match_flag_t>& match_flags = result.directories;
  DirectoryMap<char> visit_flags(db, false);

  // The terms a record's own name matches. When the terms match on names
  // alone, that's worked out once for each distinct name (see find_impl).
  constexpr bool kByName = TermNameMatch<std::remove_cvref_t<Match>>;
  std::optional<NameMap<match_flag_t>> name_terms;
  if constexpr(kByName) {
    name_terms.emplace(db, [&](StringView name) {
      match_flag_t terms = 0;
      for(int i = 0; i < term_count; ++i) {
        if(match.matches_name(i, name)) {
          terms |= kMatchFlags[i];
        }
      }
      return terms;
    });
  }
  auto const terms_matched = [&](auto h) -> match_flag_t {
    if constexpr(kByName) {
      return (*name_terms)[h];
    }
    else {
      match_flag_t terms = 0;
      for(int i = 0; i < term_count; ++i) {
        if(match(i, db, h)) {
          terms |= kMatchFlags[i];
        }
      }
      return terms;
    }
  };

  Directory const root = db.root();
  std::vector<Directory> directory_stack;
  {
    FSDB_PROFILE_NODE(find_paths_impl__dir);

    for(Directory const dir : db.directories()) {
      if(visit_flags[dir]) {
        continue;
      }

      directory_stack.clear();
      match_flag_t matched = 0;
      for(Directory ancestor = dir.parent(db); ancestor != root;) {
        if(visit_flags[ancestor]) {
          matched = match_flags[ancestor];
          break;
        }

        match_flags[ancestor] |= terms_matched(ancestor);

        directory_stack.push_back(ancestor);
        ancestor = ancestor.parent(db);
      }

      for(Directory const dir : std::views::reverse(directory_stack)) {
        visit_flags[dir] = true;
        match_flags[dir] |= matched;
        matched = match_flags[dir];
      }

      if(matched != full_match) {
        matched |= terms_matched(dir);
      }

      visit_flags[dir] = true;
      match_flags[dir] |= matched;
    }
  }

  {
    FSDB_PROFILE_NODE(find_paths_impl_files);
    for(File const file : db.files()) {
      match_flag_t matched = match_flags[file.parent(db)];
      if(matched != full_match) {
        matched |= terms_matched(file);
      }

      if(matched == full_match) {
        result.files[file] = true;
      }
    }
  }
  return result;
}

// Writes the records of the range whose paths match, files to fout and
// directories to dout.
template <typename Range, typename Match, typename FileOutputIterator, typename DirectoryOutputIterator>
void find_paths_impl(
    Database const& db,
    Range&& records,
    Match&& match,
    FileOutputIterator&& fout,
    DirectoryOutputIterator&& dout) {
  PathMatches const matches = match_paths(db, match);
  FSDB_PROFILE_NODE(find_paths_impl_rec);
  for(Record const r : records) {
    if(Directory const dir = r.as_directory()) {
      if(matches.matches(dir)) {
        *dout++ = dir;
      }
    }
    else if(File file = r.as_file(); matches.matches(file)) {
      *fout++ = file;
    }
  }
}
} // namespace detail

// Writes the files whose names match to out, as Files.
template <typename Match, typename OutputIterator>
void find_files(Database const& db, Match&& match, OutputIterator&& out) {
  detail::find_impl(
      db,
      db.files(),
      std::forward<Match>(match),
      std::forward<OutputIterator>(out));
}

// Writes the directories whose names match to out, as Directories.
template <typename Match, typename OutputIterator>
void find_directories(Database const& db, Match&& match, OutputIterator&& out) {
  detail::find_impl(
      db,
      db.directories(),
      std::forward<Match>(match),
      std::forward<OutputIterator>(out));
}

// Writes the records of the range whose names match to out, such as to
// narrow earlier results.
template <typename Range, typename Match, typename OutputIterator>
void find_records(Database const& db, Range&& records, Match&& match, OutputIterator&& out) {
  detail::find_impl(
      db,
      std::forward<Range>(records),
      std::forward<Match>(match),
      std::forward<OutputIterator>(out));
}

// These find the records where every term matches the name of the record or
// one of the directories above it: in the whole database, among a range of
// records, or among a range with files and directories written to separate
// outputs.
template <typename Match, typename OutputIterator>
void find_paths(Database const& db, Match&& match, OutputIterator&& out) {
  // Every file and then every directory, as db.records() gives them, but
  // without working out each one's kind.
  detail::PathMatches const matches = detail::match_paths(db, match);
  for(File file : db.files()) {
    if(matches.matches(file)) {
      *out++ = file;
    }
  }
  for(Directory directory : db.directories()) {
    if(matches.matches(directory)) {
      *out++ = directory;
    }
  }
};

template <typename Range, typename Match, typename OutputIterator>
void find_paths(Database const& db, Range&& records, Match&& match, OutputIterator&& out) {
  detail::find_paths_impl(
      db,
      std::forward<Range>(records),
      std::forward<Match>(match),
      out,
      out);
};

template <typename Range, typename Match, typename FileOutputIterator, typename DirectoryOutputIterator>
void find_paths(
    Database const& db,
    Range&& records,
    Match&& match,
    FileOutputIterator&& fout,
    DirectoryOutputIterator&& dout) {
  detail::find_paths_impl(
      db,
      std::forward<Range>(records),
      std::forward<Match>(match),
      std::forward<FileOutputIterator>(fout),
      std::forward<DirectoryOutputIterator>(dout));
};

namespace detail {

// The records below a directory: its range of the path ordinal. The root has
// no record, so its descendants are every record.
Ordinal::ViewType descendant_view(Database const& db, Directory directory);

// Steps through the path ordinal one record at a time.
class DescendantCursor {
 public:
  using Position = Ordinal::ContainerType::const_iterator;

  DescendantCursor() = default;
  DescendantCursor(Database const&, Position position, Position, Record)
      : position_(position) {
  }

  Record get() const {
    return *position_;
  }

  void next() {
    ++position_;
  }

  friend bool operator==(DescendantCursor const& a, DescendantCursor const& b) {
    return a.position_ == b.position_;
  }

 private:
  Position position_;
};

// The first position in [from, end) that isn't below the directory. Probes
// 1, 2, 4, ... records ahead, then searches within the last step, so it's
// cheap whether the directory has few descendants or many.
Ordinal::ContainerType::const_iterator skip_descendants(
    Database const& db,
    Directory directory,
    Ordinal::ContainerType::const_iterator from,
    Ordinal::ContainerType::const_iterator end);

// Steps from child to child through the path ordinal. A child directory's
// descendants come straight after it, so they're skipped by galloping to the
// first record that isn't below it. One record, such as the one whose
// siblings these are, can also be skipped.
class ChildCursor {
 public:
  using Position = Ordinal::ContainerType::const_iterator;

  ChildCursor() = default;
  ChildCursor(Database const& db, Position position, Position end, Record skip)
      : db_(&db)
      , position_(position)
      , end_(end)
      , skip_(skip) {
    skip_unwanted();
  }

  Record get() const {
    return *position_;
  }

  void next() {
    advance();
    skip_unwanted();
  }

  friend bool operator==(ChildCursor const& a, ChildCursor const& b) {
    return a.position_ == b.position_;
  }

 private:
  void skip_unwanted() {
    if(position_ != end_ && skip_ && *position_ == skip_) {
      advance();
    }
  }

  void advance() {
    Directory const dir = position_->as_directory();
    ++position_;
    if(dir) {
      position_ = skip_descendants(*db_, dir, position_, end_);
    }
  }

  Database const* db_ = nullptr;
  Position position_;
  Position end_;
  Record skip_;
};

// The records found by walking part of the path ordinal with a Cursor.
template <typename Cursor>
class BasicRelativeRange {
 public:
  using Position = Ordinal::ContainerType::const_iterator;

  class iterator {
   public:
    // The references are values, so it's only a forward iterator in the
    // C++20 sense, the same as std::views::iota.
    using iterator_concept = std::forward_iterator_tag;
    using iterator_category = std::input_iterator_tag;
    using value_type = Record;
    using reference = Record;
    using difference_type = std::ptrdiff_t;

    iterator() = default;

    Record operator*() const {
      return cursor_.get();
    }

    iterator& operator++() {
      cursor_.next();
      return *this;
    }

    iterator operator++(int) {
      iterator result = *this;
      ++*this;
      return result;
    }

    friend bool operator==(iterator const& a, iterator const& b) {
      return a.cursor_ == b.cursor_;
    }

   private:
    friend class BasicRelativeRange;
    explicit iterator(Cursor cursor)
        : cursor_(cursor) {
    }

    Cursor cursor_;
  };

  BasicRelativeRange(Database const& db, Ordinal::ViewType view, Record skip = {})
      : db_(&db)
      , first_(view.begin())
      , last_(view.end())
      , skip_(skip) {
  }

  iterator begin() const {
    return iterator(Cursor(*db_, first_, last_, skip_));
  }

  iterator end() const {
    return iterator(Cursor(*db_, last_, last_, Record()));
  }

  bool empty() const {
    return begin() == end();
  }

 private:
  Database const* db_;
  Position first_;
  Position last_;
  Record skip_;
};

} // namespace detail

// Siblings are the children of the same parent, less the record itself.
using DescendantRange = detail::BasicRelativeRange<detail::DescendantCursor>;
using ChildRange = detail::BasicRelativeRange<detail::ChildCursor>;
using SiblingRange = ChildRange;

// The records below a directory, in path order: each directory comes before
// its own descendants. The root's descendants are every record. These ranges
// walk the database's own order, so like a container's iterators they're only
// valid until the database changes.
inline DescendantRange descendants(Database const& db, Directory directory) {
  return {db, detail::descendant_view(db, directory)};
}

// The records directly inside a directory, in path order. Each child
// directory's descendants are skipped without being visited. Only valid until
// the database changes.
inline ChildRange children(Database const& db, Directory directory) {
  return {db, detail::descendant_view(db, directory)};
}

// The other records in the same directory as rec, in path order. Only valid
// until the database changes.
inline SiblingRange siblings(Database const& db, Record rec) {
  return {db, detail::descendant_view(db, rec.parent(db)), rec};
}

// Calls fn with each record below the directory, in path order: each
// directory comes before its own descendants. The root's descendants are
// every record. The path ordinal always exists, and a directory's descendants
// are the records straight after it there.
template <typename Fn>
void for_each_descendant(Database const& db, Directory directory, Fn&& fn) {
  for(Record rec : detail::descendant_view(db, directory)) {
    fn(rec);
  }
}

// Calls fn with each record directly inside the directory, in path order.
// Each child directory's descendants are skipped without being visited.
template <typename Fn>
void for_each_child(Database const& db, Directory directory, Fn&& fn) {
  for(Record rec : children(db, directory)) {
    fn(rec);
  }
}

// Calls fn with each other record in the same directory as rec, in path
// order.
template <typename Fn>
void for_each_sibling(Database const& db, Record rec, Fn&& fn) {
  for(Record sibling : siblings(db, rec)) {
    fn(sibling);
  }
}

// Calls fn with each directory above rec, from its parent up.
template <typename Fn>
void for_each_ancestor(Database const& db, Record rec, Fn&& fn) {
  for(Directory dir : ancestors(db, rec)) {
    fn(dir);
  }
}

// The deepest directory that contains both records, where a directory counts
// as containing itself. That's the root if they have no other directory in
// common.
Directory common_ancestor(Database const& db, Record a, Record b);

// The number of records below the directory, without visiting them.
std::size_t descendant_count(Database const& db, Directory directory);

// What descendant_totals finds below a directory.
struct DescendantTotals {
  std::size_t files = 0;
  std::size_t directories = 0;
  // The total size of the files, if the database has file sizes.
  std::optional<std::uint64_t> file_bytes;
};

// Counts the files and directories below the directory and adds up the
// files' sizes, without computing the size of every directory.
DescendantTotals descendant_totals(Database const& db, Directory directory);

// Up to n of the records below the directory with the largest values of
// attr, largest first. For dates that's the most recent. Directories are
// only included if the database has the attribute for them. Throws
// std::invalid_argument for an attribute that isn't a size or a date, or that
// the database doesn't have for files.
std::vector<Record> largest(
    Database const& db,
    Directory directory,
    std::size_t n,
    RecordAttribute attr);

} // namespace fsdb

#endif // FSDB_ALGORITHM_HPP
