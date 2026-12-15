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
#ifndef FSDB_RECORDMATCH_HPP
#define FSDB_RECORDMATCH_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/detail/CaseFold.hpp"

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <type_traits>
#include <utility>
#include <vector>

namespace fsdb {

// A match that depends only on a record's name, which matches_name decides.
// Searches give these each distinct name once, rather than each record,
// since many records share names (see NameMap).
template <typename Match>
concept NameMatch = requires(Match const& match, StringView name) {
  { match.matches_name(name) } -> std::convertible_to<bool>;
};

// The same for a list of terms matched one at a time, as find_paths does.
template <typename Match>
concept TermNameMatch = requires(Match const& match, std::size_t term, StringView name) {
  { match.matches_name(term, name) } -> std::convertible_to<bool>;
};

// Matches names containing the term.
class MatchName {
 public:
  explicit MatchName(StringView term)
      : term_(term.begin(), term.end()) {
  }

  // A File or Directory reads its name without working out which table it's
  // in, which matters to searches that go through a table at a time.
  bool operator()(Database const& db, File file) const {
    return matches_name(file.name(db));
  }
  bool operator()(Database const& db, Directory directory) const {
    return matches_name(directory.name(db));
  }
  bool operator()(Database const& db, Record rec) const {
    return matches_name(rec.name(db));
  }

  bool matches_name(StringView name) const {
    return name.find(term_) != StringView::npos;
  }

 private:
  std::string term_;
};

// Matches names containing the term, ignoring the case of ASCII letters.
class MatchNameNoCase {
 public:
  explicit MatchNameNoCase(StringView term)
      : term_(detail::fold_case(term)) {
  }

  // See MatchName.
  bool operator()(Database const& db, File file) const {
    return matches_name(file.name(db));
  }
  bool operator()(Database const& db, Directory directory) const {
    return matches_name(directory.name(db));
  }
  bool operator()(Database const& db, Record rec) const {
    return matches_name(rec.name(db));
  }

  bool matches_name(StringView name) const {
    return detail::contains_folded(name, term_);
  }

 private:
  std::string term_;
};

// A match for each of a list of terms. find_paths matches them one term at a
// time (see TermNameMatch), and MatchAll and MatchAny combine them.
template <typename Match>
class MatchList {
 public:
  template <typename Container>
  explicit MatchList(Container const& terms) {
    match_.reserve(terms.size());
    std::ranges::transform(terms, std::back_inserter(match_), [](auto&& t) {
      return Match(std::forward<decltype(t)>(t));
    });
  }

  template <typename T>
  MatchList(std::initializer_list<T> terms) {
    match_.reserve(terms.size());
    for(auto&& t : terms) {
      match_.emplace_back(std::move(t));
    }
  }

  std::size_t size() const {
    return match_.size();
  }

  auto begin() const {
    return match_.begin();
  }

  auto end() const {
    return match_.end();
  }

  template <RecordHandle Handle>
  bool operator()(std::size_t term_id, Database const& db, Handle h) const {
    return match_[term_id](db, h);
  }

  bool matches_name(std::size_t term_id, StringView name) const
    requires NameMatch<Match>
  {
    return match_[term_id].matches_name(name);
  }

 private:
  std::vector<Match> match_;
};

// One match, as a list of a single term, for find_paths, which takes a list.
// find_paths could take single matches as they are instead.
template <typename Match>
class MatchScalar {
 public:
  template <typename T>
    requires(!std::is_same_v<std::remove_cvref_t<T>, MatchScalar>)
  explicit MatchScalar(T&& t)
      : match_(std::forward<T>(t)) {
  }

  std::size_t size() const {
    return 1;
  }

  auto begin() const {
    return &match_;
  }

  auto end() const {
    return begin() + 1;
  }

  template <RecordHandle Handle>
  bool operator()(std::size_t, Database const& db, Handle h) const {
    return match_(db, h);
  }

  bool matches_name(std::size_t, StringView name) const
    requires NameMatch<Match>
  {
    return match_.matches_name(name);
  }

 private:
  Match match_;
};

// Matches the records that every term matches.
template <typename Match>
class MatchAll : public MatchList<Match> {
 public:
  using MatchList<Match>::MatchList;
  using MatchList<Match>::operator();
  using MatchList<Match>::matches_name;
  template <RecordHandle Handle>
  bool operator()(Database const& db, Handle h) const {
    return std::ranges::all_of(*this, [h, &db](Match const& match) {
      return match(db, h);
    });
  }

  bool matches_name(StringView name) const
    requires NameMatch<Match>
  {
    return std::ranges::all_of(*this, [name](Match const& match) {
      return match.matches_name(name);
    });
  }
};

// Matches the records that any of the terms match.
template <typename Match>
class MatchAny : public MatchList<Match> {
 public:
  using MatchList<Match>::MatchList;
  using MatchList<Match>::operator();
  using MatchList<Match>::matches_name;
  template <RecordHandle Handle>
  bool operator()(Database const& db, Handle h) const {
    return std::ranges::any_of(*this, [h, &db](Match const& match) {
      return match(db, h);
    });
  }

  bool matches_name(StringView name) const
    requires NameMatch<Match>
  {
    return std::ranges::any_of(*this, [name](Match const& match) {
      return match.matches_name(name);
    });
  }
};

using MatchAnyName = MatchAny<MatchName>;
using MatchAnyNameNoCase = MatchAny<MatchNameNoCase>;
using MatchAllNames = MatchAll<MatchName>;
using MatchAllNamesNoCase = MatchAll<MatchNameNoCase>;

} // namespace fsdb
#endif // FSDB_RECORDCOMPARE_HPP