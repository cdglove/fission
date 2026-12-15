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
#include "fsdb/View.hpp"

#include <algorithm>
#include <boost/iterator/function_output_iterator.hpp>
#include <boost/regex.hpp>
#include <boost/throw_exception.hpp>
#include <cstdint>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "Access.hpp"
#include "OrdinalOrder.hpp"
#include "Ordinals.hpp"
#include "PathString.hpp"
#include "RecordObserver.hpp"
#include "daily/algorithm/ParallelSort.hpp"
#include "fsdb/Algorithm.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/NameMap.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/RecordMatch.hpp"
#include "fsdb/detail/CaseFold.hpp"

namespace fsdb {

// ----------------------------------------------------------------------------
// ViewFilter
// ----------------------------------------------------------------------------

namespace {

// Whether a term is found in paths rather than names, because it has a
// separator in it, which a name can't. An expression's \ escapes, so only a /
// counts.
bool is_path_term(std::string_view term, bool regex) {
  if(regex) {
    return term.find('/') != std::string_view::npos;
  }
  return term.find_first_of(PathView::separators) != std::string_view::npos;
}

bool has_separator(StringView s) {
  return s.find_first_of(PathView::separators) != StringView::npos;
}

boost::regex compile_regex(std::string const& pattern, bool case_sensitive) {
  boost::regex::flag_type flags = boost::regex::perl;
  if(!case_sensitive) {
    flags |= boost::regex::icase;
  }
  try {
    return boost::regex(pattern, flags);
  }
  catch(boost::regex_error const& e) {
    BOOST_THROW_EXCEPTION(
        std::invalid_argument(
            "Invalid regular expression \"" + pattern + "\": " + e.what()));
  }
}

} // namespace

ViewFilter& ViewFilter::match_paths(bool match) {
  match_paths_ = match;
  return *this;
}

ViewFilter& ViewFilter::case_sensitive(bool sensitive) {
  case_sensitive_ = sensitive;
  return *this;
}

ViewFilter& ViewFilter::kinds(RecordKinds kinds) {
  kinds_ = kinds;
  return *this;
}

ViewFilter ViewFilter::terms(std::vector<std::string> terms) {
  if(std::ranges::any_of(terms, &std::string::empty)) {
    BOOST_THROW_EXCEPTION(
        std::invalid_argument("A filter's terms can't be empty."));
  }
  if(terms.size() > kMaxTerms) {
    BOOST_THROW_EXCEPTION(
        std::invalid_argument("Too many terms for a filter."));
  }
  ViewFilter filter;
  filter.terms_ = std::move(terms);
  return filter;
}

ViewFilter ViewFilter::regex(std::string pattern) {
  if(pattern.empty()) {
    BOOST_THROW_EXCEPTION(
        std::invalid_argument("A filter's expression can't be empty."));
  }
  // Ignoring case doesn't change whether it's valid.
  compile_regex(pattern, true);
  ViewFilter filter;
  filter.regex_ = std::move(pattern);
  return filter;
}

bool ViewFilter::matches_all() const {
  return terms_.empty() && regex_.empty() && kinds_ == RecordKinds::All;
}

namespace {

bool kind_matches(RecordKinds kinds, Record rec) {
  return daily::any(
      kinds & (rec.is_directory() ? RecordKinds::Directories : RecordKinds::Files));
}

// Whether every name or path containing term also contains previous.
bool term_implies(
    std::string const& term,
    bool term_case_sensitive,
    std::string const& previous,
    bool previous_case_sensitive) {
  if(previous_case_sensitive) {
    // A match ignoring case doesn't mean the case matches.
    return term_case_sensitive && term.find(previous) != std::string::npos;
  }
  return detail::fold_case(term).find(detail::fold_case(previous)) !=
         std::string::npos;
}

} // namespace

bool ViewFilter::narrows(ViewFilter const& previous) const {
  if(daily::empty(kinds_)) {
    return true;
  }
  // Every kind this keeps, previous has to keep.
  if(!daily::is_subset_of(kinds_, previous.kinds_)) {
    return false;
  }
  // What one expression matches isn't compared with what another, or with
  // text terms, so previous's has to be this one's, found in the same
  // places. A match that minds case is also one that doesn't.
  if(!previous.regex_.empty()) {
    bool const own_name_only = !previous.match_paths_ &&
                               !is_path_term(previous.regex_, true);
    return regex_ == previous.regex_ &&
           (case_sensitive_ || !previous.case_sensitive_) &&
           !(own_name_only && match_paths_);
  }
  // Each of previous's text terms has to be matched wherever one of these
  // is, which an expression isn't compared with either.
  return std::ranges::all_of(previous.terms_, [&](std::string const& p) {
    // Where previous finds p only in the record's own name, a term found in
    // a directory above, or in the path, doesn't put it there. Otherwise a
    // name or path holding t holds p, and as p has no separator, a path
    // holding it has a name holding it.
    bool const own_name_only = !previous.match_paths_ && !is_path_term(p, false);
    return std::ranges::any_of(terms_, [&](std::string const& t) {
      if(own_name_only && (match_paths_ || is_path_term(t, false))) {
        return false;
      }
      return term_implies(t, case_sensitive_, p, previous.case_sensitive_);
    });
  });
}

namespace detail {

namespace {

// Whether text starts with prefix, ignoring the case of ASCII letters if
// folded, where prefix has been through fold_case already.
bool starts_with(StringView text, StringView prefix, bool folded) {
  if(prefix.size() > text.size()) {
    return false;
  }
  if(!folded) {
    return text.starts_with(prefix);
  }
  return std::ranges::equal(text.substr(0, prefix.size()), prefix, {}, [](char c) {
    return static_cast<char>(fold_case(c));
  });
}

bool ends_with(StringView text, StringView suffix, bool folded) {
  if(suffix.size() > text.size()) {
    return false;
  }
  return starts_with(text.substr(text.size() - suffix.size()), suffix, folded);
}

// One of a filter's terms, ready to match names, or paths if on_path.
class TermMatcher {
 public:
  TermMatcher(std::string const& term, bool regex, bool case_sensitive)
      : on_path_(is_path_term(term, regex)) {
    if(regex) {
      kind_ = Kind::Regex;
      regex_ = compile_regex(term, case_sensitive);
      return;
    }
    kind_ = case_sensitive ? Kind::Text : Kind::FoldedText;
    text_ = case_sensitive ? term : fold_case(term);
    if(on_path_) {
      // Paths are matched with / between names, see FilterMatcher::path.
      std::ranges::replace_if(text_, &PathView::is_separator, Path::separator);
      std::size_t const last = text_.rfind(Path::separator);
      last_piece_ = text_.substr(last + 1);
      std::size_t const previous = last == 0
                                       ? std::string::npos
                                       : text_.rfind(Path::separator, last - 1);
      std::size_t const before = previous == std::string::npos ? 0 : previous + 1;
      piece_before_last_ = text_.substr(before, last - before);
    }
  }

  bool on_path() const {
    return on_path_;
  }
  bool is_regex() const {
    return kind_ == Kind::Regex;
  }

  // Whether the term is in text: a name, or a path made by
  // FilterMatcher::path if on_path.
  bool matches(StringView text) const {
    switch(kind_) {
      case Kind::Text:
        return text.find(text_) != StringView::npos;
      case Kind::FoldedText:
        return contains_folded(text, text_);
      case Kind::Regex:
        try {
          // Reusing the results saves allocating them for each search.
          // Names and paths are one line each, so ^ and $ are their ends.
          thread_local boost::match_results<char const*> results;
          return boost::regex_search(
              text.data(),
              text.data() + text.size(),
              results,
              *regex_,
              boost::match_single_line | boost::match_any);
        }
        catch(std::runtime_error const&) {
          // Boost.Regex gave up: the search was too complex.
          return false;
        }
    }
    return false;
  }

  // For text on a path: false if the term can't be found in the record's
  // path at a place that ends in its name, or at the separator before it.
  // Anywhere else is in the path of the directory above it. The part after
  // the term's last separator has to start the name, or if that's empty,
  // the part before has to end the parent's.
  bool may_end_at(Database const& db, Record rec) const {
    BOOST_ASSERT(on_path_ && !is_regex());
    bool const folded = kind_ == Kind::FoldedText;
    StringView const name = rec.name(db);
    // Names with separators in, such as /, are at the top, where the term
    // can end anywhere.
    if(has_separator(name)) {
      return true;
    }
    if(!last_piece_.empty()) {
      return starts_with(name, last_piece_, folded);
    }
    Directory const parent = rec.parent(db);
    if(!parent || parent == db.root()) {
      return true;
    }
    StringView const parent_name = parent.name(db);
    return has_separator(parent_name) ||
           ends_with(parent_name, piece_before_last_, folded);
  }

 private:
  enum class Kind { Text, FoldedText, Regex };

  Kind kind_ = Kind::Text;
  bool on_path_;
  // Folded for FoldedText.
  std::string text_;
  // For text on a path: the parts after its last separator and between its
  // last two.
  std::string last_piece_;
  std::string piece_before_last_;
  std::optional<boost::regex> regex_;
};

// Matches a filter one record at a time, as find_matches would for many.
class FilterMatcher {
 public:
  explicit FilterMatcher(ViewFilter const& filter)
      : kinds_(filter.kinds())
      , match_paths_(filter.match_paths()) {
    if(!filter.regex().empty()) {
      terms_.emplace_back(filter.regex(), true, filter.case_sensitive());
    }
    else {
      terms_.reserve(filter.terms().size());
      for(std::string const& term : filter.terms()) {
        terms_.emplace_back(term, false, filter.case_sensitive());
      }
    }
  }

  std::vector<TermMatcher> const& terms() const {
    return terms_;
  }
  bool match_paths() const {
    return match_paths_;
  }
  RecordKinds kinds() const {
    return kinds_;
  }
  // Whether a record's parent, as well as its name, decides whether it
  // matches.
  bool uses_paths() const {
    return match_paths_ || std::ranges::any_of(terms_, [](TermMatcher const& t) {
             return t.on_path();
           });
  }

  // The record's path, as terms on paths are matched against: as
  // Record::path makes it, with / between names on every system.
  static void path(Database const& db, Record rec, std::string& out) {
    assign_path(db, rec, out);
    if constexpr(PathView::separators.size() > 1) {
      std::ranges::replace_if(out, &PathView::is_separator, Path::separator);
    }
  }

  bool operator()(Database const& db, Record rec) const {
    if(!kind_matches(kinds_, rec)) {
      return false;
    }
    // Each term on names has to match the name of the record, or with
    // match_paths, of a directory above it, other than the root.
    std::uint32_t names = 0;
    for(std::size_t i = 0; i != terms_.size(); ++i) {
      if(!terms_[i].on_path()) {
        names |= std::uint32_t{1} << i;
      }
    }
    std::uint32_t matched = 0;
    auto const match_name = [&](StringView name) {
      for(std::size_t i = 0; i != terms_.size(); ++i) {
        std::uint32_t const bit = std::uint32_t{1} << i;
        if((names & bit) && !(matched & bit) && terms_[i].matches(name)) {
          matched |= bit;
        }
      }
    };
    if(names != 0) {
      match_name(rec.name(db));
      if(match_paths_) {
        Directory const root = db.root();
        for(Directory dir = rec.parent(db); matched != names && dir && dir != root;
            dir = dir.parent(db)) {
          match_name(dir.name(db));
        }
      }
      if(matched != names) {
        return false;
      }
    }
    if(names == (std::uint32_t{1} << terms_.size()) - 1) {
      return true;
    }
    thread_local std::string buffer;
    path(db, rec, buffer);
    return std::ranges::all_of(terms_, [&](TermMatcher const& t) {
      return !t.on_path() || t.matches(buffer);
    });
  }

 private:
  RecordKinds kinds_;
  bool match_paths_;
  std::vector<TermMatcher> terms_;
};

// Some of a filter's terms, for find_paths to find in each directory once.
// Terms on names are matched once for each distinct name. Text on a path is
// found in the record's path, but only at those that may_end_at allows, as
// finding it in the paths of the directories above does the rest.
class WalkMatch {
 public:
  WalkMatch(Database const& db, FilterMatcher const& matcher, std::vector<std::size_t> which)
      : terms_(&matcher.terms())
      , which_(std::move(which))
      , names_(db, [&](StringView name) {
        std::uint16_t bits = 0;
        for(std::size_t k = 0; k != which_.size(); ++k) {
          TermMatcher const& term = (*terms_)[which_[k]];
          if(!term.on_path() && term.matches(name)) {
            bits |= static_cast<std::uint16_t>(1U << k);
          }
        }
        return bits;
      }) {
    BOOST_ASSERT(which_.size() <= 16);
  }

  std::size_t size() const {
    return which_.size();
  }

  template <RecordHandle Handle>
  bool operator()(std::size_t k, Database const& db, Handle h) const {
    TermMatcher const& term = (*terms_)[which_[k]];
    if(!term.on_path()) {
      return ((names_[h] >> k) & 1U) != 0;
    }
    if(!term.may_end_at(db, h)) {
      return false;
    }
    thread_local std::string buffer;
    FilterMatcher::path(db, h, buffer);
    return term.matches(buffer);
  }

 private:
  std::vector<TermMatcher> const* terms_;
  std::vector<std::size_t> which_;
  NameMap<std::uint16_t> names_;
};

// Some of a filter's terms on names, which all have to match the record's
// own name, for find_records to match once for each distinct name.
class NamesMatch {
 public:
  NamesMatch(FilterMatcher const& matcher, std::vector<std::size_t> which)
      : terms_(&matcher.terms())
      , which_(std::move(which)) {
  }

  bool matches_name(StringView name) const {
    return std::ranges::all_of(which_, [&](std::size_t i) {
      return (*terms_)[i].matches(name);
    });
  }

  bool operator()(Database const& db, Record rec) const {
    return matches_name(rec.name(db));
  }

 private:
  std::vector<TermMatcher> const* terms_;
  std::vector<std::size_t> which_;
};

// Makes paths as FilterMatcher::path does, for records mostly in path
// order. That's the order of a walk through the tree, so the path of the
// directory before is kept with those of the directories above it, and a
// record's path adds its name to its parent's, which is usually one of them.
class OrderedPaths {
 public:
  StringView path(Database const& db, Record rec) {
    Directory const parent = rec.parent(db);
    // The directories from parent up to the first one kept, which is all
    // that's dropped above them.
    missing_.clear();
    for(Directory dir = parent;; dir = dir.parent(db)) {
      if(!dir || dir == db.root()) {
        truncate(0);
        break;
      }
      auto const kept = std::ranges::find(dirs_, dir, &Kept::dir);
      if(kept != dirs_.end()) {
        truncate(static_cast<std::size_t>(kept - dirs_.begin()) + 1);
        break;
      }
      missing_.push_back(dir);
    }
    for(Directory dir : std::views::reverse(missing_)) {
      StringView const name = dir.name(db);
      append_name(name, chain_);
      dirs_.push_back({
          .dir = dir,
          .length = chain_.size(),
          .separator_after = name.empty() || !PathView::is_separator(name.back()),
      });
    }
    path_.assign(chain_);
    append_name(rec.name(db), path_);
    return path_;
  }

 private:
  struct Kept {
    Directory dir;
    // The length of chain_ with this the last directory.
    std::size_t length;
    // As Record::path does, a name that ends in a separator, such as /,
    // isn't followed by another.
    bool separator_after;
  };

  void truncate(std::size_t count) {
    dirs_.resize(count);
    chain_.resize(dirs_.empty() ? 0 : dirs_.back().length);
  }

  // Adds a name below the last directory in dirs_.
  void append_name(StringView name, std::string& out) const {
    if(!dirs_.empty() && dirs_.back().separator_after) {
      out.push_back(Path::separator);
    }
    std::size_t const from = out.size();
    out.append(name.begin(), name.end());
    if constexpr(PathView::separators.size() > 1) {
      std::replace_if(
          out.begin() + static_cast<std::ptrdiff_t>(from),
          out.end(),
          &PathView::is_separator,
          Path::separator);
    }
  }

  std::vector<Kept> dirs_;
  // The path of the last directory in dirs_.
  std::string chain_;
  std::vector<Directory> missing_;
  std::string path_;
};

// Writes the records that match filter to out, in the order of records. For
// many records, find_records and find_paths match each distinct name once
// rather than each record, which is many times faster when names repeat, as
// they do across a database.
template <typename Range, typename Out>
void find_matches(
    Database const& db,
    ViewFilter const& filter,
    Range const& records,
    Out out) {
  if(daily::empty(filter.kinds())) {
    return;
  }
  FilterMatcher const matcher(filter);
  // Matching names, or the paths of every record, costs about the same
  // however few records there are, so for fewer records than names it's
  // cheaper to match each one, as find_records does for names.
  if(std::ranges::size(records) < db.name_count()) {
    for(Record rec : records) {
      if(matcher(db, rec)) {
        *out++ = rec;
      }
    }
    return;
  }
  // Picking out the kinds afterwards keeps the records a sized range, which
  // find_records needs to match by name.
  RecordKinds const kinds = filter.kinds();
  auto kept = boost::make_function_output_iterator([&](Record rec) {
    if(kinds == RecordKinds::All || kind_matches(kinds, rec)) {
      *out++ = rec;
    }
  });
  if(matcher.terms().empty()) {
    for(Record rec : records) {
      *kept++ = rec;
    }
    return;
  }

  // The terms are split between a pass over every record that matches
  // names once each, and paths once for each directory, then a check of
  // each record that passes for the rest. Text on a path is in the path of
  // everything below a directory whose path holds it, so it can go in the
  // first pass when it walks the directories. An expression on a path isn't,
  // since it may be anchored, so it's always left for the check.
  std::vector<std::size_t> first;
  std::vector<std::size_t> rest;
  auto const& terms = matcher.terms();
  bool const any_on_names = std::ranges::any_of(terms, [](TermMatcher const& t) {
    return !t.on_path();
  });
  bool const walk = filter.match_paths() || !any_on_names;
  for(std::size_t i = 0; i != terms.size(); ++i) {
    TermMatcher const& t = terms[i];
    bool const in_first = !t.on_path() || (walk && !t.is_regex());
    (in_first ? first : rest).push_back(i);
  }

  OrderedPaths paths;
  auto checked = boost::make_function_output_iterator([&](Record rec) {
    if(!rest.empty()) {
      StringView const path = paths.path(db, rec);
      for(std::size_t i : rest) {
        if(!terms[i].matches(path)) {
          return;
        }
      }
    }
    *kept++ = rec;
  });
  if(first.empty()) {
    for(Record rec : records) {
      *checked++ = rec;
    }
  }
  else if(walk) {
    find_paths(db, records, WalkMatch(db, matcher, std::move(first)), checked);
  }
  else {
    find_records(db, records, NamesMatch(matcher, std::move(first)), checked);
  }
}

// Calls fn with a std::type_identity of the comparison an ordinal of the
// attribute uses.
template <typename Fn>
decltype(auto) with_comparison(RecordAttribute attribute, Fn&& fn) {
  switch(attribute) {
    case RecordAttribute::Name:
      return fn(std::type_identity<RecordCompareName>{});
    case RecordAttribute::Path:
      return fn(std::type_identity<RecordComparePath>{});
    case RecordAttribute::Size:
      return fn(std::type_identity<RecordCompareSize>{});
    case RecordAttribute::ModifiedDate:
      return fn(std::type_identity<RecordCompareModifiedDate>{});
    case RecordAttribute::CreatedDate:
      return fn(std::type_identity<RecordCompareCreatedDate>{});
    case RecordAttribute::AccessedDate:
      return fn(std::type_identity<RecordCompareAccessedDate>{});
    case RecordAttribute::None:
    case RecordAttribute::NumRecordAttributes:
      break;
  }
  BOOST_THROW_EXCEPTION(
      std::invalid_argument("Views can't be sorted by this attribute."));
}

using Order = std::variant<
    OrderFor<RecordCompareName>,
    OrderFor<RecordComparePath>,
    OrderFor<RecordCompareSize>,
    OrderFor<RecordCompareModifiedDate>,
    OrderFor<RecordCompareCreatedDate>,
    OrderFor<RecordCompareAccessedDate>>;

Order make_order(RecordAttribute attribute, Database const& db) {
  return with_comparison(attribute, [&](auto c) -> Order {
    using Comparison = decltype(c)::type;
    return Order(std::in_place_type<OrderFor<Comparison>>, db);
  });
}

// Whether a change to a record can change its place in the order.
bool changes_order(RecordAttribute sort, RecordChange change) {
  switch(sort) {
    case RecordAttribute::Name:
      return change == RecordChange::Name;
    case RecordAttribute::Path:
      return change == RecordChange::Name || change == RecordChange::Parent;
    case RecordAttribute::Size:
      return change == RecordChange::Size;
    case RecordAttribute::ModifiedDate:
      return change == RecordChange::Modified;
    case RecordAttribute::CreatedDate:
      return change == RecordChange::Created;
    case RecordAttribute::AccessedDate:
      return change == RecordChange::Accessed;
    case RecordAttribute::None:
    case RecordAttribute::NumRecordAttributes:
      break;
  }
  return false;
}

// Views report a reset rather than list more edits than this.
constexpr std::size_t kMaxEdits = 4096;

} // namespace

// The part of a View that the database tells about changes. It stays where
// it is while the View handle moves.
class ViewState final : public RecordObserver {
 public:
  using Container = Ordinal::ContainerType;

  // Finds the view's records. It isn't kept up to date until it's
  // registered.
  static std::unique_ptr<ViewState> make(
      Database const& db,
      RecordAttribute sort,
      std::optional<ViewFilter> filter,
      Executor& executor);
  // Builds a view of the records in from that match filter.
  static std::unique_ptr<ViewState> refine(ViewState const& from, ViewFilter filter);

  ViewState(Database const& db, RecordAttribute sort, std::optional<ViewFilter> filter);
  ~ViewState();

  ViewState(ViewState const&) = delete;
  ViewState& operator=(ViewState const&) = delete;

  // From now on the database tells it about changes, until it's destroyed.
  void register_with(Database& db);

  bool valid() const {
    return valid_;
  }
  Database const& database() const {
    return *db_;
  }
  RecordAttribute sort_attribute() const {
    return sort_;
  }
  ViewFilter const* filter() const {
    return filter_ ? &*filter_ : nullptr;
  }
  bool is_alias() const {
    return alias_ != nullptr;
  }
  Container const& records() const {
    return alias_ ? alias_->records_ : own_;
  }
  std::optional<std::size_t> position(Record rec) const;
  ViewChanges take_changes() {
    return std::exchange(changes_, {});
  }

  void on_added(Record rec) override;
  void on_bulk_added(AddedRecords const& added, Executor& executor) override;
  void on_removing(Record rec) override;
  void on_changing(Record rec, RecordChange change) override;
  void on_changed(Record rec, RecordChange change) override;
  void on_values_changed(RecordChange change) override;
  void on_remapped(Remap const& remap) override;
  void on_reset() override;
  void on_ordinal_untracking(RecordAttribute which) override;
  void on_column_removing(RecordAttribute which) override;

 private:
  bool matches(Record rec) const {
    return !matcher_ || (*matcher_)(*db_, rec);
  }
  // Whether a change can change which records match.
  bool changes_matches(RecordChange change) const;
  // Where rec is, or would be, in the order.
  std::size_t place(Record rec) const;
  // Puts rec in its place in own_, returning where.
  std::size_t insert(Record rec);
  void sort_own();
  // For a change that moves a record in path order, which moves everything
  // below it with it.
  void begin_block_change(Record rec, bool rematches);
  void end_block_change(Record rec, bool rematches);
  void edit(ViewEdit::Kind kind, std::size_t position);
  void reset_changes();

  Database const* db_;
  // The database it's registered with, which is db_.
  Database* registered_ = nullptr;
  RecordAttribute sort_;
  std::optional<ViewFilter> filter_;
  std::optional<FilterMatcher> matcher_;
  Order order_;
  bool valid_ = true;
  // The ordinal read in place of own_, if there is one.
  Ordinal const* alias_ = nullptr;
  Container own_;
  ViewChanges changes_;

  // The records a change affects, outside path order, found by on_changing
  // for on_changed, with whether each was in the view. The first is the
  // record changed, which is the only one the change can move.
  struct Affected {
    Record rec;
    bool was_member;
  };
  std::vector<Affected> affected_;

  // A change that moves a block of records in path order, between
  // on_changing and on_changed.
  struct Block {
    // How many were taken out.
    std::size_t size = 0;
    // The ones to put back: the members, or, if which match can change,
    // every record in the block. Kept only by views with their own list.
    std::vector<Record> records;
  };
  std::optional<Block> block_;
};

ViewState::ViewState(Database const& db, RecordAttribute sort, std::optional<ViewFilter> filter)
    : db_(&db)
    , sort_(sort)
    , filter_(std::move(filter))
    , order_(make_order(sort, db)) {
  if(filter_) {
    matcher_.emplace(*filter_);
  }
}

ViewState::~ViewState() {
  if(registered_) {
    Access::remove_observer(*registered_, *this);
  }
}

void ViewState::register_with(Database& db) {
  BOOST_ASSERT(&db == db_ && !registered_);
  Access::add_observer(db, *this);
  registered_ = &db;
}

std::unique_ptr<ViewState> ViewState::make(
    Database const& db,
    RecordAttribute sort,
    std::optional<ViewFilter> filter,
    Executor& executor) {
  if(filter && filter->matches_all()) {
    filter.reset();
  }
  auto state = std::make_unique<ViewState>(db, sort, std::move(filter));
  Ordinal const& ordinal = db.ordinal(sort);
  ViewFilter const* f = state->filter();
  if(ordinal.active()) {
    if(!f) {
      state->alias_ = &ordinal;
    }
    else {
      // The ordinal is in order already, and keeping only the matches
      // doesn't change that.
      find_matches(db, *f, ordinal.records(), std::back_inserter(state->own_));
    }
  }
  else if(!f) {
    with_comparison(sort, [&](auto c) {
      using Comparison = decltype(c)::type;
      append_sorted_records<Comparison>(db, nullptr, executor, state->own_);
    });
  }
  else {
    // Only the matches need sorting. The path ordinal has every record.
    std::vector<Record> found;
    find_matches(
        db,
        *f,
        db.ordinal(RecordAttribute::Path).records(),
        std::back_inserter(found));
    AddedRecords const only = only_these(db, found);
    with_comparison(sort, [&](auto c) {
      using Comparison = decltype(c)::type;
      append_sorted_records<Comparison>(db, &only, executor, state->own_);
    });
  }
  return state;
}

std::unique_ptr<ViewState> ViewState::refine(ViewState const& from, ViewFilter filter) {
  BOOST_ASSERT(from.valid());
  BOOST_ASSERT(!from.filter() || filter.narrows(*from.filter()));
  BOOST_ASSERT(!filter.matches_all());
  auto state = std::make_unique<ViewState>(*from.db_, from.sort_, std::move(filter));
  // from's records are in order, so the matches are too.
  find_matches(
      *from.db_,
      *state->filter(),
      from.records(),
      std::back_inserter(state->own_));
  return state;
}

std::size_t ViewState::place(Record rec) const {
  Container const& records = this->records();
  return std::visit(
      [&](auto const& order) {
        return static_cast<std::size_t>(
            records.lower_bound(records.begin(), records.end(), rec, order) -
            records.begin());
      },
      order_);
}

std::optional<std::size_t> ViewState::position(Record rec) const {
  if(!valid_ || !rec) {
    return std::nullopt;
  }
  std::size_t const at = place(rec);
  Container const& records = this->records();
  if(at != records.size() && records[at] == rec) {
    return at;
  }
  return std::nullopt;
}

std::size_t ViewState::insert(Record rec) {
  BOOST_ASSERT(!alias_);
  std::size_t const at = place(rec);
  own_.insert(own_.begin() + static_cast<std::ptrdiff_t>(at), rec);
  return at;
}

void ViewState::sort_own() {
  InlineExecutor executor;
  with_comparison(sort_, [&](auto c) {
    using Comparison = decltype(c)::type;
    resort<Comparison>(*db_, own_, executor);
  });
}

bool ViewState::changes_matches(RecordChange change) const {
  if(!matcher_ || daily::empty(matcher_->kinds()) || matcher_->terms().empty()) {
    return false;
  }
  return change == RecordChange::Name ||
         (matcher_->uses_paths() && change == RecordChange::Parent);
}

void ViewState::edit(ViewEdit::Kind kind, std::size_t position) {
  if(changes_.reset) {
    return;
  }
  if(changes_.edits.size() == kMaxEdits) {
    reset_changes();
    return;
  }
  changes_.edits.push_back({.kind = kind, .position = position});
}

void ViewState::reset_changes() {
  changes_.reset = true;
  changes_.edits.clear();
  changes_.edits.shrink_to_fit();
}

void ViewState::on_added(Record rec) {
  if(!valid_ || !matches(rec)) {
    return;
  }
  // An ordinal is told first, so it has the record already.
  std::size_t const at = alias_ ? place(rec) : insert(rec);
  edit(ViewEdit::Kind::Inserted, at);
}

void ViewState::on_bulk_added(AddedRecords const& added, Executor& executor) {
  if(!valid_ || (matcher_ && daily::empty(matcher_->kinds()))) {
    return;
  }
  // Sorted as the ordinals sort them, then the matches kept, in order.
  std::vector<Record> found = with_comparison(sort_, [&](auto c) {
    using Comparison = decltype(c)::type;
    return sorted_records<Comparison>(*db_, &added, executor);
  });
  if(matcher_) {
    std::erase_if(found, [&](Record rec) { return !matches(rec); });
  }
  if(found.empty()) {
    return;
  }

  if(found.size() > kMaxEdits) {
    // An ordinal has them already.
    if(!alias_) {
      std::visit([&](auto const& order) { merge_sorted(own_, found, order); }, order_);
    }
    reset_changes();
    return;
  }

  // In order, each one's place counts those inserted before it.
  for(Record rec : found) {
    std::size_t const at = alias_ ? place(rec) : insert(rec);
    edit(ViewEdit::Kind::Inserted, at);
  }
}

void ViewState::on_removing(Record rec) {
  if(!valid_) {
    return;
  }
  if(alias_) {
    // The ordinal was told first, so the record has gone from it already,
    // but can still be read, which places it where it was.
    edit(ViewEdit::Kind::Removed, place(rec));
    return;
  }
  if(auto at = position(rec)) {
    own_.erase(own_.begin() + static_cast<std::ptrdiff_t>(*at));
    edit(ViewEdit::Kind::Removed, *at);
  }
}

void ViewState::on_changing(Record rec, RecordChange change) {
  affected_.clear();
  block_.reset();
  if(!valid_) {
    return;
  }
  bool const reorders = changes_order(sort_, change);
  bool const rematches = changes_matches(change);
  if(reorders && sort_ == RecordAttribute::Path) {
    begin_block_change(rec, rematches);
    return;
  }
  // A change to a directory's path is a change to the paths of everything
  // below it, which can move them in path order, change whether they match,
  // and at least changes how they're shown.
  bool const subtree = rec.is_directory() && (change == RecordChange::Name ||
                                              change == RecordChange::Parent);
  if(!reorders && !rematches && !subtree) {
    if(auto at = position(rec)) {
      edit(ViewEdit::Kind::Updated, *at);
    }
    return;
  }

  affected_.push_back({.rec = rec, .was_member = false});
  if(subtree) {
    PathOrdinal const& path = Access::ordinals(*db_).path();
    for(Record below : path.get_descendant_range(path.find(rec))) {
      affected_.push_back({.rec = below, .was_member = false});
    }
  }
  for(Affected& a : affected_) {
    a.was_member = position(a.rec).has_value();
  }

  // If the record moves, it's taken out while it can still be found. An
  // ordinal moves it itself.
  if(reorders && affected_.front().was_member) {
    std::size_t const at = *position(rec);
    if(!alias_) {
      own_.erase(own_.begin() + static_cast<std::ptrdiff_t>(at));
    }
    edit(ViewEdit::Kind::Removed, at);
  }
}

void ViewState::begin_block_change(Record rec, bool rematches) {
  // In path order a record is followed by everything below it, and so are the
  // members of a view in path order, so the members among them are a block.
  PathOrdinal const& path = Access::ordinals(*db_).path();
  auto const at = path.find(rec);
  auto const below_end = rec.is_directory() ? path.get_descendant_range(at).end()
                                            : std::next(at);
  std::size_t const first = place(rec);
  std::size_t const last = below_end == path.end() ? records().size()
                                                   : place(*below_end);

  block_.emplace();
  block_->size = last - first;
  if(rematches) {
    // Which of them match can change, so all are checked again.
    block_->records.assign(at, below_end);
  }
  else if(!alias_) {
    // The members stay members, and keep their order among themselves.
    block_->records.assign(
        own_.begin() + static_cast<std::ptrdiff_t>(first),
        own_.begin() + static_cast<std::ptrdiff_t>(last));
  }
  // Taken out while they can still be found. An ordinal moves them itself.
  if(!alias_) {
    own_.erase(
        own_.begin() + static_cast<std::ptrdiff_t>(first),
        own_.begin() + static_cast<std::ptrdiff_t>(last));
  }
  for(std::size_t i = 0; i != block_->size; ++i) {
    edit(ViewEdit::Kind::Removed, first);
  }
}

void ViewState::end_block_change(Record rec, bool rematches) {
  // Where the record goes, whether or not it's a member, which is where the
  // block goes. An ordinal has moved it there already.
  std::size_t const first = place(rec);
  std::size_t count = block_->size;
  if(!alias_) {
    std::vector<Record>& members = block_->records;
    if(rematches) {
      std::erase_if(members, [&](Record r) { return !matches(r); });
    }
    // The block's order among itself doesn't change, only where it goes.
    own_.insert(
        own_.begin() + static_cast<std::ptrdiff_t>(first),
        members.begin(),
        members.end());
    count = members.size();
  }
  for(std::size_t i = 0; i != count; ++i) {
    edit(ViewEdit::Kind::Inserted, first + i);
  }
  block_.reset();
}

void ViewState::on_changed(Record rec, RecordChange change) {
  if(!valid_) {
    return;
  }
  if(block_) {
    end_block_change(rec, changes_matches(change));
    return;
  }
  if(affected_.empty()) {
    return;
  }
  BOOST_ASSERT(affected_.front().rec == rec);
  bool const reorders = changes_order(sort_, change);
  bool const rematches = changes_matches(change);

  std::vector<std::size_t> removed;
  std::vector<Record> inserted;
  std::vector<Record> updated;
  for(Affected const& a : affected_) {
    bool const now_member = rematches ? matches(a.rec) : a.was_member;
    if(reorders && &a == &affected_.front()) {
      // If it was a member, on_changing took it out.
      if(now_member) {
        inserted.push_back(a.rec);
      }
    }
    else if(a.was_member && !now_member) {
      removed.push_back(*position(a.rec));
    }
    else if(!a.was_member && now_member) {
      inserted.push_back(a.rec);
    }
    else if(a.was_member) {
      updated.push_back(a.rec);
    }
  }
  affected_.clear();

  // Outside path order, what's below a directory is spread through the view,
  // so the positions are put in order: removed from the last, so that those
  // before stay the same, and inserted from the first, so that each counts
  // those before it.
  std::ranges::sort(removed, std::greater<>());
  for(std::size_t at : removed) {
    BOOST_ASSERT(!alias_);
    own_.erase(own_.begin() + static_cast<std::ptrdiff_t>(at));
    edit(ViewEdit::Kind::Removed, at);
  }

  if(!alias_) {
    for(Record r : inserted) {
      insert(r);
    }
  }
  std::vector<std::size_t> places;
  places.reserve(inserted.size());
  for(Record r : inserted) {
    places.push_back(*position(r));
  }
  std::ranges::sort(places);
  for(std::size_t at : places) {
    edit(ViewEdit::Kind::Inserted, at);
  }

  for(Record r : updated) {
    edit(ViewEdit::Kind::Updated, *position(r));
  }
}

void ViewState::on_values_changed(RecordChange change) {
  if(!valid_) {
    return;
  }
  // An ordinal sorts itself.
  if(!alias_ && changes_order(sort_, change)) {
    sort_own();
  }
  // Any of the records may show different values.
  reset_changes();
}

void ViewState::on_remapped(Remap const& remap) {
  if(!valid_) {
    return;
  }
  // Compaction keeps the order of ids, so the order doesn't change.
  if(!alias_) {
    for(Record& rec : own_) {
      rec = remap(rec);
    }
  }
  // But the records have different ids.
  reset_changes();
}

void ViewState::on_reset() {
  valid_ = false;
  block_.reset();
  alias_ = nullptr;
  own_.clear();
  own_.shrink_to_fit();
  affected_.clear();
  reset_changes();
}

void ViewState::on_column_removing(RecordAttribute which) {
  // The records can't be kept in order without the column, so the view is
  // emptied, as if the database were replaced.
  if(which == sort_) {
    on_reset();
  }
}

void ViewState::on_ordinal_untracking(RecordAttribute which) {
  if(alias_ && which == sort_) {
    // The ordinal is about to let its records go, so the view keeps its own.
    own_.assign(alias_->begin(), alias_->end());
    alias_ = nullptr;
  }
}

} // namespace detail

bool ViewFilter::matches(Database const& db, Record rec) const {
  return detail::FilterMatcher(*this)(db, rec);
}

// ----------------------------------------------------------------------------
// View
// ----------------------------------------------------------------------------

namespace {
// What a view without state reads.
Ordinal::ContainerType const& no_records() {
  static Ordinal::ContainerType const empty;
  return empty;
}
} // namespace

View::View() = default;
View::View(View&& other) noexcept = default;
View& View::operator=(View&& other) noexcept = default;
View::~View() = default;

View::View(std::unique_ptr<detail::ViewState> state)
    : state_(std::move(state)) {
}

bool View::valid() const {
  return state_ && state_->valid();
}

RecordAttribute View::sort_attribute() const {
  if(!valid()) {
    BOOST_THROW_EXCEPTION(std::logic_error("The view isn't valid."));
  }
  return state_->sort_attribute();
}

ViewFilter const* View::filter() const {
  return state_ ? state_->filter() : nullptr;
}

bool View::is_alias() const {
  return state_ && state_->is_alias();
}

std::size_t View::size() const {
  return state_ ? state_->records().size() : 0;
}

bool View::empty() const {
  return size() == 0;
}

Record View::operator[](std::size_t index) const {
  BOOST_ASSERT(index < size());
  return state_->records()[index];
}

View::const_iterator View::begin() const {
  return state_ ? state_->records().begin() : no_records().begin();
}

View::const_iterator View::end() const {
  return state_ ? state_->records().end() : no_records().end();
}

std::optional<std::size_t> View::position(Record rec) const {
  return state_ ? state_->position(rec) : std::nullopt;
}

ViewChanges View::take_changes() {
  return state_ ? state_->take_changes() : ViewChanges{};
}

// ----------------------------------------------------------------------------
// PreparedView
// ----------------------------------------------------------------------------

PreparedView::PreparedView(std::unique_ptr<detail::ViewState> state)
    : state_(std::move(state)) {
}

PreparedView::PreparedView(PreparedView&& other) noexcept = default;
PreparedView& PreparedView::operator=(PreparedView&& other) noexcept = default;
PreparedView::~PreparedView() = default;

// ----------------------------------------------------------------------------
// Database
// ----------------------------------------------------------------------------

PreparedView Database::prepare_view(
    RecordAttribute sort,
    std::optional<ViewFilter> filter) const {
  detail::InlineExecutor executor;
  return prepare_view_with(sort, std::move(filter), executor);
}

PreparedView Database::prepare_view_with(
    RecordAttribute sort,
    std::optional<ViewFilter> filter,
    detail::Executor& executor) const {
  return PreparedView(
      detail::ViewState::make(*this, sort, std::move(filter), executor));
}

PreparedView Database::prepare_refined_view(View const& from, ViewFilter filter) const {
  BOOST_ASSERT(!from.valid() || &from.state_->database() == this);
  // Only a filter that narrows the view's can be applied to its records.
  if(!from.valid() || (from.filter() && !filter.narrows(*from.filter()))) {
    BOOST_THROW_EXCEPTION(
        std::invalid_argument("The filter doesn't narrow the view's filter."));
  }
  if(filter.matches_all()) {
    return prepare_view(from.sort_attribute());
  }
  return PreparedView(detail::ViewState::refine(*from.state_, std::move(filter)));
}

View Database::make_view(PreparedView&& prepared) {
  if(!prepared.state_ || &prepared.state_->database() != this) {
    BOOST_THROW_EXCEPTION(
        std::logic_error("The view was prepared from a different database."));
  }
  std::unique_ptr<detail::ViewState> state = std::move(prepared.state_);
  state->register_with(*this);
  return View(std::move(state));
}

View Database::make_view(RecordAttribute sort, std::optional<ViewFilter> filter) {
  return make_view(prepare_view(sort, std::move(filter)));
}

} // namespace fsdb
