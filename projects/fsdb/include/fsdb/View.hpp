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
#ifndef FSDB_VIEW_HPP
#define FSDB_VIEW_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "daily/utility/EnumMaskOperations.hpp"
#include "fsdb/Ordinal.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"

namespace fsdb {

class Database;

namespace detail {
class ViewState;
} // namespace detail

// Which kinds of record a view keeps.
enum class RecordKinds {
  None = 0,
  Files = 1,
  Directories = 2,
  All = Files | Directories,
};
DAILY_ENABLE_ENUM_MASK(RecordKinds)

// Which records a view keeps: those of the kinds it keeps that match its
// search, which is either text terms, made by terms, or one regular
// expression, made by regex. A default constructed filter has no search.
//
// Every text term has to match. A term is found in a record's name, or with
// match_paths, in the name of the record or of any directory above it. A
// term with a path separator in it can't be part of a name, so it's found in
// the record's path instead, as Record::path makes it, with or without
// match_paths. On Windows either separator in a term matches either in a
// path.
//
// An expression is Perl syntax (Boost.Regex), searched for in the same
// places: in names, or if it has a / in it, in the record's own path. ^ and $
// are the ends of the name or path. A search that Boost.Regex gives up on as
// too complex doesn't match.
//
// case_sensitive applies to both.
class ViewFilter {
 public:
  // Matching paths handles up to this many text terms.
  static constexpr std::size_t kMaxTerms = 16;

  // Matches every record, of the kinds it keeps.
  ViewFilter() = default;

  // Matches the records every term matches. Throws std::invalid_argument for
  // an empty term, or more than kMaxTerms.
  static ViewFilter terms(std::vector<std::string> terms);
  // Matches the records the expression matches. Throws std::invalid_argument
  // for an empty or invalid expression.
  static ViewFilter regex(std::string pattern);

  ViewFilter& match_paths(bool match);
  ViewFilter& case_sensitive(bool sensitive);
  ViewFilter& kinds(RecordKinds kinds);

  bool match_paths() const {
    return match_paths_;
  }
  bool case_sensitive() const {
    return case_sensitive_;
  }
  RecordKinds kinds() const {
    return kinds_;
  }
  // The text terms, if it was made by terms.
  std::vector<std::string> const& terms() const {
    return terms_;
  }
  // The expression, or empty if it wasn't made by regex.
  std::string const& regex() const {
    return regex_;
  }

  // Whether this matches every record, which a view doesn't need a filter
  // for.
  bool matches_all() const;
  bool matches(Database const& db, Record rec) const;
  // Whether every record this matches is also matched by previous, which
  // means the records it matches can be found among previous's. This is
  // decided from the filters alone, so it can be false when the records
  // happen to be the same.
  bool narrows(ViewFilter const& previous) const;

  friend bool operator==(ViewFilter const& a, ViewFilter const& b) = default;

 private:
  bool match_paths_ = false;
  bool case_sensitive_ = true;
  RecordKinds kinds_ = RecordKinds::All;
  std::vector<std::string> terms_;
  std::string regex_;
};

// A change to a view's records.
struct ViewEdit {
  enum class Kind {
    // A record was put at the position, moving those from there on down one.
    Inserted,
    // The record at the position was taken out, moving those after it up one.
    Removed,
    // The record at the position changed without moving.
    Updated,
  };

  Kind kind;
  // Where it was at the time, with the edits before it applied.
  std::size_t position;

  friend bool operator==(ViewEdit const& a, ViewEdit const& b) = default;
};

// What changed in a view since the changes were last taken.
struct ViewChanges {
  // Too much changed to list, or the records were replaced. Nothing kept
  // from before, such as positions or records, can be relied on. edits is
  // empty.
  bool reset = false;
  // In the order they happened.
  std::vector<ViewEdit> edits;

  bool empty() const {
    return !reset && edits.empty();
  }
};

// A view whose records have been found but which the database doesn't keep
// up to date yet, so they can't be read. Made by Database::prepare_view, and
// turned into a View by Database::make_view.
class PreparedView {
 public:
  PreparedView(PreparedView&& other) noexcept;
  PreparedView& operator=(PreparedView&& other) noexcept;
  ~PreparedView();

 private:
  friend class Database;
  explicit PreparedView(std::unique_ptr<detail::ViewState> state);

  std::unique_ptr<detail::ViewState> state_;
};

// The records of a database that match a filter, in the order of one of their
// attributes, which the database keeps up to date as it changes. Made by
// Database::make_view.
//
// Without a filter, and where the database maintains an ordinal for the
// attribute, a view reads the ordinal rather than keeping its own list.
//
// A view is read under the same rules as the database, and destroying or
// assigning to one is a change to the database: nothing else may use the
// database at the same time.
class View {
 public:
  using const_iterator = Ordinal::ContainerType::const_iterator;

  // Has no records and isn't kept up to date.
  View();
  View(View&& other) noexcept;
  View& operator=(View&& other) noexcept;
  ~View();

  // False if this view was default constructed or moved from, or the
  // database's records were replaced all at once (see ViewChanges::reset).
  // Such a view has no records.
  bool valid() const;

  // Throws std::logic_error if the view isn't valid.
  RecordAttribute sort_attribute() const;
  // Null if the view keeps every record.
  ViewFilter const* filter() const;
  // Whether the view reads an ordinal rather than keeping its own list.
  bool is_alias() const;

  std::size_t size() const;
  bool empty() const;
  // In ascending order.
  Record operator[](std::size_t index) const;
  const_iterator begin() const;
  const_iterator end() const;
  // Where the record is, if it's in the view.
  std::optional<std::size_t> position(Record rec) const;

  // What changed since the last call, which resets them.
  ViewChanges take_changes();

 private:
  friend class Database;
  explicit View(std::unique_ptr<detail::ViewState> state);

  std::unique_ptr<detail::ViewState> state_;
};

} // namespace fsdb

#endif // FSDB_VIEW_HPP
