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

#include <algorithm>
#include <boost/test/unit_test.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "OrdinalOrder.hpp"
#include "RecordCompare.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/View.hpp"

namespace fsdb {

inline std::ostream& operator<<(std::ostream& out, RecordAttribute a) {
  return out << static_cast<int>(a);
}

inline std::ostream& operator<<(std::ostream& out, ViewFilter const& f) {
  out << "{";
  for(auto const& t : f.terms()) {
    out << t << " ";
  }
  return out << "paths=" << f.match_paths() << " cs=" << f.case_sensitive()
             << " kinds=" << daily::to_bits(f.kinds()) << "}";
}

inline std::ostream& operator<<(std::ostream& out, ViewEdit::Kind kind) {
  switch(kind) {
    case ViewEdit::Kind::Inserted:
      return out << "Inserted";
    case ViewEdit::Kind::Removed:
      return out << "Removed";
    case ViewEdit::Kind::Updated:
      return out << "Updated";
  }
  return out << "?";
}

inline std::ostream& operator<<(std::ostream& out, ViewEdit const& edit) {
  return out << edit.kind << "@" << edit.position;
}

inline std::ostream& operator<<(std::ostream& out, ViewChanges const& changes) {
  out << "{reset=" << changes.reset << " edits=[";
  for(ViewEdit const& e : changes.edits) {
    out << e << " ";
  }
  return out << "]}";
}

} // namespace fsdb

namespace {

using fsdb::Database;
using fsdb::DatabaseCreationInfo;
using fsdb::Directory;
using fsdb::File;
using fsdb::PreparedView;
using fsdb::Record;
using fsdb::RecordAttribute;
using fsdb::RecordKinds;
using fsdb::RecordProperties;
using fsdb::View;
using fsdb::ViewChanges;
using fsdb::ViewEdit;
using fsdb::ViewFilter;
using Kind = fsdb::ViewEdit::Kind;

using Edits = std::vector<ViewEdit>;
Edits edits(std::initializer_list<ViewEdit> list) {
  return {list};
}

constexpr std::array kSorts = {
    RecordAttribute::Name,
    RecordAttribute::Path,
    RecordAttribute::Size,
    RecordAttribute::ModifiedDate,
    RecordAttribute::CreatedDate,
    RecordAttribute::AccessedDate};

// ----------------------------------------------------------------------------
// Helpers
// ----------------------------------------------------------------------------

DatabaseCreationInfo make_info(bool tracked) {
  DatabaseCreationInfo info;
  info.include_file_size(true)
      .include_file_created(true)
      .include_file_modified(true)
      .include_file_accessed(true)
      .include_directory_size(true)
      .include_directory_created(true)
      .include_directory_modified(true)
      .include_directory_accessed(true);
  if(tracked) {
    info.track_name_ordinal(true)
        .track_size_ordinal(true)
        .track_created_ordinal(true)
        .track_accessed_ordinal(true)
        .track_modified_ordinal(true);
  }
  return info;
}

ViewFilter make_filter(
    std::vector<std::string> const& terms,
    bool paths = false,
    bool case_sensitive = true,
    RecordKinds kinds = RecordKinds::All) {
  return ViewFilter::terms(terms)
      .match_paths(paths)
      .case_sensitive(case_sensitive)
      .kinds(kinds);
}

ViewFilter make_regex(std::string pattern, bool paths = false, bool case_sensitive = true) {
  return ViewFilter::regex(std::move(pattern))
      .match_paths(paths)
      .case_sensitive(case_sensitive);
}

RecordProperties plain_props(std::string const& name) {
  return RecordProperties(name).size(1).created(2).accessed(3).modified(4);
}

std::string fold(std::string s) {
  for(char& c : s) {
    if(c >= 'a' && c <= 'z') {
      c = static_cast<char>(c - 'a' + 'A');
    }
  }
  return s;
}

// An independent statement of what a filter matches.
bool reference_matches(Database const& db, ViewFilter const& filter, Record rec) {
  if(daily::empty(
         filter.kinds() &
         (rec.is_directory() ? RecordKinds::Directories : RecordKinds::Files))) {
    return false;
  }
  auto const has = [&](std::string text, std::string term, bool regex) {
    if(regex) {
      auto flags = std::regex::ECMAScript;
      if(!filter.case_sensitive()) {
        flags |= std::regex::icase;
      }
      return std::regex_search(text, std::regex(term, flags));
    }
    if(!filter.case_sensitive()) {
      text = fold(text);
      term = fold(term);
    }
    return text.find(term) != std::string::npos;
  };
  auto const term_matches = [&](std::string term, bool regex) {
    bool const on_path = regex ? term.find('/') != std::string::npos
                               : term.find_first_of(fsdb::PathView::separators) !=
                                     std::string::npos;
    if(on_path) {
      std::string path = rec.path(db).string();
      if(!regex) {
        std::ranges::replace_if(path, &fsdb::PathView::is_separator, '/');
        std::ranges::replace_if(term, &fsdb::PathView::is_separator, '/');
      }
      return has(path, term, regex);
    }
    bool matched = has(std::string(rec.name(db)), term, regex);
    if(filter.match_paths()) {
      for(Directory dir = rec.parent(db); !matched && dir && dir != db.root();
          dir = dir.parent(db)) {
        matched = has(std::string(dir.name(db)), term, regex);
      }
    }
    return matched;
  };
  if(!filter.regex().empty() && !term_matches(filter.regex(), true)) {
    return false;
  }
  return std::ranges::all_of(filter.terms(), [&](std::string const& term) {
    return term_matches(term, false);
  });
}

void sort_like_view(Database const& db, RecordAttribute sort, std::vector<Record>& v) {
  using namespace fsdb;
  switch(sort) {
    case RecordAttribute::Name:
      std::ranges::sort(v, OrderFor<RecordCompareName>(db));
      return;
    case RecordAttribute::Path:
      std::ranges::sort(v, OrderFor<RecordComparePath>(db));
      return;
    case RecordAttribute::Size:
      std::ranges::sort(v, OrderFor<RecordCompareSize>(db));
      return;
    case RecordAttribute::ModifiedDate:
      std::ranges::sort(v, OrderFor<RecordCompareModifiedDate>(db));
      return;
    case RecordAttribute::CreatedDate:
      std::ranges::sort(v, OrderFor<RecordCompareCreatedDate>(db));
      return;
    case RecordAttribute::AccessedDate:
      std::ranges::sort(v, OrderFor<RecordCompareAccessedDate>(db));
      return;
    default:
      BOOST_FAIL("bad sort");
  }
}

// Brute force. With use_reference the independent matcher replaces
// ViewFilter::matches.
std::vector<Record> expected_records(
    Database const& db,
    RecordAttribute sort,
    std::optional<ViewFilter> const& filter,
    bool use_reference = false) {
  std::vector<Record> out;
  for(Record rec : db.records()) {
    if(!filter || (use_reference ? reference_matches(db, *filter, rec)
                                 : filter->matches(db, rec))) {
      out.push_back(rec);
    }
  }
  sort_like_view(db, sort, out);
  return out;
}

// Empty if the view holds exactly the records, else what differs.
std::string view_difference(View const& view, std::vector<Record> const& expected) {
  std::ostringstream out;
  if(view.size() != expected.size()) {
    out << "size " << view.size() << " != expected " << expected.size();
    return out.str();
  }
  std::size_t i = 0;
  for(Record rec : view) {
    if(rec != expected[i]) {
      out << "index " << i << " is " << rec << ", expected " << expected[i];
      return out.str();
    }
    ++i;
  }
  return {};
}

void check_view(
    Database const& db,
    View const& view,
    RecordAttribute sort,
    std::optional<ViewFilter> const& filter,
    bool use_reference = true) {
  std::string const diff = view_difference(
      view,
      expected_records(db, sort, filter, use_reference));
  BOOST_TEST(diff.empty());
}

std::set<std::string> names_of(Database const& db, View const& view) {
  std::set<std::string> names;
  for(Record rec : view) {
    names.insert(std::string(rec.name(db)));
  }
  return names;
}

// ----------------------------------------------------------------------------
// A database that changes at random
// ----------------------------------------------------------------------------

class World {
 public:
  World(bool tracked, unsigned seed, int dirs, int files)
      : db(make_info(tracked))
      , rng(seed)
      , min_records(static_cast<std::size_t>(dirs + files) / 2) {
    for(int i = 0; i != dirs; ++i) {
      add_directory_random();
    }
    for(int i = 0; i != files; ++i) {
      add_file_random();
    }
  }

  Database db;
  std::mt19937 rng;
  unsigned counter = 0;
  std::size_t min_records = 0;
  bool compacted = false;

  std::size_t rand(std::size_t n) {
    return rng() % n;
  }

  std::vector<Directory> dirs_with_root() const {
    std::vector<Directory> out{db.root()};
    for(Directory d : db.directories()) {
      out.push_back(d);
    }
    return out;
  }
  std::vector<Directory> dirs() const {
    std::vector<Directory> out;
    for(Directory d : db.directories()) {
      out.push_back(d);
    }
    return out;
  }
  std::vector<File> files() const {
    std::vector<File> out;
    for(File f : db.files()) {
      out.push_back(f);
    }
    return out;
  }

  RecordProperties random_props(std::string const& name) {
    std::uint64_t const size = rand(20);
    auto const created = static_cast<std::time_t>(1000 + rand(40));
    auto const accessed = static_cast<std::time_t>(1000 + rand(40));
    auto const modified = static_cast<std::time_t>(1000 + rand(40));
    return RecordProperties(name).size(size).created(created).accessed(accessed).modified(
        modified);
  }

  std::string random_name(bool directory) {
    static std::array const words = {
        "foo",
        "bar",
        "Foo",
        "BAR",
        "foobar",
        "baz",
        "src",
        "Src",
        "docs",
        "test",
        "a_b",
        "readme",
        "FooBar",
        "oba"};
    static std::array const exts = {".txt", ".c", ".H", ""};
    std::string name = words[rand(std::size(words))];
    name += "_" + std::to_string(rand(30));
    if(!directory) {
      name += exts[rand(std::size(exts))];
    }
    return name;
  }

  bool name_free(Directory parent, std::string const& name, Record except) const {
    return std::ranges::none_of(db.records(), [&](Record r) {
      return r != except && r.parent(db) == parent && r.name(db) == name;
    });
  }

  // Siblings can't share names, so that paths are unique.
  std::string fresh_name(Directory parent, bool directory, Record except = {}) {
    for(int i = 0; i != 10; ++i) {
      std::string name = random_name(directory);
      if(name_free(parent, name, except)) {
        return name;
      }
    }
    return "zz" + std::to_string(counter++);
  }

  template <typename T>
  T const& pick(std::vector<T> const& v) {
    return v[rand(v.size())];
  }

  void add_file_random() {
    Directory parent = pick(dirs_with_root());
    std::string const name = fresh_name(parent, false);
    db.add_file(parent, random_props(name));
  }

  void add_directory_random() {
    Directory parent = pick(dirs_with_root());
    std::string const name = fresh_name(parent, true);
    db.add_directory(parent, random_props(name));
  }

  bool within(Directory x, Directory d) const {
    for(Directory y = x; y; y = y.parent(db)) {
      if(y == d) {
        return true;
      }
    }
    return false;
  }

  std::size_t descendants(Directory d) const {
    std::size_t n = 0;
    for(Record r : db.records()) {
      if(r != Record(d) && within(r.parent(db), d)) {
        ++n;
      }
    }
    return n;
  }

  std::string small_bulk() {
    std::size_t const count = 5 + rand(26);
    std::vector<Directory> const parents = dirs_with_root();
    {
      auto adder = db.begin_bulk_add();
      for(std::size_t i = 0; i != count; ++i) {
        Directory parent = pick(parents);
        std::string const name = random_name(i % 5 == 0) + "_b" +
                                 std::to_string(counter++);
        if(i % 5 == 0) {
          adder.add_directory_unordered(parent, random_props(name));
        }
        else {
          adder.add_file_unordered(parent, random_props(name));
        }
      }
    }
    return "bulk " + std::to_string(count);
  }

  Directory big_add(std::size_t count) {
    Directory top = db.add_directory(db.root(), plain_props("bulk_big"));
    {
      auto adder = db.begin_bulk_add();
      for(std::size_t i = 0; i != count; ++i) {
        std::string const name = random_name(false) + "_big" + std::to_string(i);
        adder.add_file_unordered(top, random_props(name));
      }
    }
    return top;
  }

  // Applies one random change, returning what it was.
  std::string step() {
    compacted = false;
    std::size_t r = rand(100);
    if(db.record_count() < min_records) {
      r = rand(20);
    }
    std::vector<Directory> const all_dirs = dirs_with_root();
    std::vector<Directory> const dir_list = dirs();
    std::vector<File> const file_list = files();
    if(r < 18) {
      add_file_random();
      return "add_file";
    }
    if(r < 25) {
      add_directory_random();
      return "add_directory";
    }
    if(r < 30) {
      if(file_list.empty()) {
        return "none";
      }
      File f = pick(file_list);
      db.remove(f);
      return "remove file";
    }
    if(r < 33) {
      std::vector<Directory> empties;
      for(Directory d : dir_list) {
        if(descendants(d) == 0) {
          empties.push_back(d);
        }
      }
      if(empties.empty()) {
        return "none";
      }
      db.remove(pick(empties));
      return "remove empty directory";
    }
    if(r < 35) {
      if(dir_list.empty()) {
        return "none";
      }
      Directory d = pick(dir_list);
      if(descendants(d) > 30) {
        return "none";
      }
      db.remove_tree(d);
      return "remove_tree";
    }
    if(r < 47) {
      if(file_list.empty()) {
        return "none";
      }
      File f = pick(file_list);
      std::string const name = fresh_name(f.parent(db), false, f);
      db.rename(f, name);
      return "rename file to " + name;
    }
    if(r < 53) {
      if(dir_list.empty()) {
        return "none";
      }
      Directory d = pick(dir_list);
      std::string const name = fresh_name(d.parent(db), true, d);
      db.rename(d, name);
      return "rename directory to " + name;
    }
    if(r < 61) {
      if(file_list.empty()) {
        return "none";
      }
      File f = pick(file_list);
      Directory to = pick(all_dirs);
      std::string const name(f.name(db));
      if(to == f.parent(db) || !name_free(to, name, f)) {
        return "none";
      }
      db.move(f, to);
      return "move file";
    }
    if(r < 65) {
      if(dir_list.empty()) {
        return "none";
      }
      Directory d = pick(dir_list);
      Directory to = pick(all_dirs);
      std::string const name(d.name(db));
      if(to == d.parent(db) || within(to, d) || !name_free(to, name, d)) {
        return "none";
      }
      db.move(d, to);
      return "move directory";
    }
    if(r < 86) {
      bool const directory = !dir_list.empty() && rand(4) == 0;
      std::uint64_t const size = rand(20);
      auto const time = static_cast<std::time_t>(1000 + rand(40));
      std::size_t const which = (r - 65) / 5;
      if(directory) {
        Directory d = pick(dir_list);
        switch(which) {
          case 0:
            db.set_size(d, size);
            break;
          case 1:
            db.set_modified(d, time);
            break;
          case 2:
            db.set_created(d, time);
            break;
          default:
            db.set_accessed(d, time);
            break;
        }
        return "set attribute of directory";
      }
      if(file_list.empty()) {
        return "none";
      }
      File f = pick(file_list);
      switch(which) {
        case 0:
          db.set_size(f, size);
          break;
        case 1:
          db.set_modified(f, time);
          break;
        case 2:
          db.set_created(f, time);
          break;
        default:
          db.set_accessed(f, time);
          break;
      }
      return "set attribute of file";
    }
    if(r < 94) {
      return small_bulk();
    }
    if(r < 96) {
      db.compact();
      compacted = true;
      return "compact";
    }
    add_file_random();
    return "add_file";
  }
};

// What a view can show of a record.
struct Snap {
  std::string name;
  std::string path;
  std::uint64_t size = 0;
  std::time_t created = 0;
  std::time_t modified = 0;
  std::time_t accessed = 0;
  friend bool operator==(Snap const&, Snap const&) = default;
};

using SnapMap = std::map<Record, Snap>;

SnapMap snapshot(Database const& db) {
  SnapMap out;
  for(Record rec : db.records()) {
    out[rec] = Snap{
        .name = std::string(rec.name(db)),
        .path = rec.path(db).string(),
        .size = rec.size(db),
        .created = rec.created(db),
        .modified = rec.modified(db),
        .accessed = rec.accessed(db)};
  }
  return out;
}

struct Entry {
  Record rec;
  Snap snap;
  // Put in by an edit, so nothing is known of it until the edits are done.
  bool fresh = false;
  bool updated = false;
};

// Makes a view of from's records that match filter, as one step.
View refine(Database& db, View const& from, ViewFilter filter) {
  return db.make_view(db.prepare_refined_view(from, std::move(filter)));
}

// A view with a copy of its records kept up to date from its changes alone.
struct Tracked {
  Tracked(
      Database& db,
      std::string label_,
      RecordAttribute sort_,
      std::optional<ViewFilter> filter_,
      bool tracked_)
      : label(std::move(label_))
      , sort(sort_)
      , filter(std::move(filter_))
      , tracked(tracked_)
      , view(db.make_view(sort_, filter)) {
  }

  std::string label;
  RecordAttribute sort;
  std::optional<ViewFilter> filter;
  bool tracked;
  View view;
  std::vector<Entry> shadow;

  void reload(SnapMap const& snaps) {
    shadow.clear();
    for(Record rec : view) {
      shadow.push_back(
          {.rec = rec, .snap = snaps.at(rec), .fresh = false, .updated = false});
    }
  }
};

enum class Expect {
  Anything,
  Reset,
  NoChange,
};

// Takes the view's changes and checks them, and the view, against the
// database. Returns false after reporting a failure.
bool verify(
    Database const& db,
    Tracked& t,
    SnapMap const& snaps,
    std::string const& ctx,
    Expect expect,
    bool deep) {
  std::string const where = ctx + " view " + t.label + ": ";
  auto const fail = [&](std::string const& msg) {
    BOOST_ERROR(where + msg);
    return false;
  };
  View& view = t.view;
  if(!view.valid()) {
    return fail("not valid");
  }
  ViewChanges const ch = view.take_changes();
  if(expect == Expect::Reset && !ch.reset) {
    return fail("expected reset, got none");
  }
  if(expect == Expect::NoChange && !ch.empty()) {
    std::ostringstream out;
    out << ch;
    return fail("expected no changes, got " + out.str());
  }
  if(ch.reset && !ch.edits.empty()) {
    return fail("reset with edits");
  }

  std::string const diff = view_difference(
      view,
      expected_records(db, t.sort, t.filter));
  if(!diff.empty()) {
    std::ostringstream out;
    out << "contents differ from brute force: " << diff << " changes " << ch;
    return fail(out.str());
  }

  if(ch.reset) {
    t.reload(snaps);
  }
  else {
    for(ViewEdit const& e : ch.edits) {
      switch(e.kind) {
        case Kind::Removed:
          if(e.position >= t.shadow.size()) {
            return fail("Removed past the end");
          }
          t.shadow.erase(t.shadow.begin() + static_cast<std::ptrdiff_t>(e.position));
          break;
        case Kind::Inserted:
          if(e.position > t.shadow.size()) {
            return fail("Inserted past the end");
          }
          t.shadow.insert(
              t.shadow.begin() + static_cast<std::ptrdiff_t>(e.position),
              Entry{.rec = Record(), .snap = Snap(), .fresh = true, .updated = false});
          break;
        case Kind::Updated:
          if(e.position >= t.shadow.size()) {
            return fail("Updated past the end");
          }
          t.shadow[e.position].updated = true;
          break;
      }
    }
    if(t.shadow.size() != view.size()) {
      std::ostringstream out;
      out << "after the edits " << t.shadow.size() << " records, view has "
          << view.size() << ", changes " << ch;
      return fail(out.str());
    }
    for(std::size_t i = 0; i != t.shadow.size(); ++i) {
      Entry const& entry = t.shadow[i];
      if(entry.fresh) {
        continue;
      }
      if(entry.rec != view[i]) {
        std::ostringstream out;
        out << "index " << i << " holds " << entry.rec << " but the view has "
            << view[i] << ", changes " << ch;
        return fail(out.str());
      }
      if(!entry.updated && snaps.at(entry.rec) != entry.snap) {
        std::ostringstream out;
        out << "record " << entry.rec << " at " << i << " ("
            << snaps.at(entry.rec).path
            << ") changed what it shows with no Updated, changes " << ch;
        return fail(out.str());
      }
    }
    t.reload(snaps);
  }

  bool const effective_filter = t.filter && !t.filter->matches_all();
  bool const expect_alias = !effective_filter &&
                            (t.sort == RecordAttribute::Path || t.tracked);
  if(view.is_alias() != expect_alias) {
    return fail(
        expect_alias ? "should alias an ordinal" : "shouldn't alias an ordinal");
  }
  if((view.filter() != nullptr) != effective_filter) {
    return fail("filter() disagrees");
  }

  std::size_t i = 0;
  for(Record rec : view) {
    if(deep || i % 7 == 0) {
      auto at = view.position(rec);
      if(!at || *at != i) {
        return fail("position of a member is wrong");
      }
    }
    ++i;
  }
  if(deep) {
    for(Record rec : db.records()) {
      bool const member = !t.filter || t.filter->matches(db, rec);
      if(!member && view.position(rec)) {
        return fail("position of a non-member isn't empty");
      }
    }
  }
  return true;
}

struct ViewSpec {
  char const* label;
  RecordAttribute sort;
  std::optional<ViewFilter> filter;
};

std::vector<ViewSpec> model_specs() {
  using A = RecordAttribute;
  return {
      {.label = "name", .sort = A::Name, .filter = std::nullopt},
      {.label = "path", .sort = A::Path, .filter = std::nullopt},
      {.label = "size", .sort = A::Size, .filter = std::nullopt},
      {.label = "modified", .sort = A::ModifiedDate, .filter = std::nullopt},
      {.label = "created", .sort = A::CreatedDate, .filter = std::nullopt},
      {.label = "accessed", .sort = A::AccessedDate, .filter = std::nullopt},
      {.label = "name+foo", .sort = A::Name, .filter = make_filter({"foo"})},
      {.label = "size+foo,bar paths nocase",
       .sort = A::Size,
       .filter = make_filter({"foo", "bar"}, true, false)},
      {.label = "path+a files nocase",
       .sort = A::Path,
       .filter = make_filter({"a"}, false, false, RecordKinds::Files)},
      {.label = "modified+src paths dirs",
       .sort = A::ModifiedDate,
       .filter = make_filter({"src"}, true, true, RecordKinds::Directories)},
      {.label = "created+Foo paths",
       .sort = A::CreatedDate,
       .filter = make_filter({"Foo"}, true, true)},
      {.label = "accessed files only",
       .sort = A::AccessedDate,
       .filter = make_filter({}, false, true, RecordKinds::Files)},
      {.label = "name+test paths nocase",
       .sort = A::Name,
       .filter = make_filter({"test", "oba"}, true, false)},
      {.label = "size+separator term and name nocase",
       .sort = A::Size,
       .filter = make_filter({"FOO/B", "txt"}, false, false)},
      {.label = "path+regex on path nocase",
       .sort = A::Path,
       .filter = make_regex("bar[^/]*/[^/]*\\.c$", false, false)},
  };
}

// Debug builds check far fewer records and steps to keep the run to seconds.
#ifdef NDEBUG
constexpr int kDirs = 40;
constexpr int kFiles = 260;
constexpr int kSteps = 250;
constexpr unsigned kSeeds = 4;
#else
constexpr int kDirs = 15;
constexpr int kFiles = 85;
constexpr int kSteps = 60;
constexpr unsigned kSeeds = 3;
#endif

void run_model(bool tracked, unsigned seed, int steps, bool big) {
  World w(tracked, seed, kDirs, kFiles);
  std::vector<Tracked> views;
  views.reserve(32);
  for(ViewSpec const& spec : model_specs()) {
    views.emplace_back(w.db, spec.label, spec.sort, spec.filter, tracked);
  }
  std::string const base = "tracked=" + std::to_string(tracked) +
                           " seed=" + std::to_string(seed);
  {
    SnapMap const snaps = snapshot(w.db);
    for(Tracked& t : views) {
      t.reload(snaps);
      if(!verify(w.db, t, snaps, base + " initial", Expect::NoChange, true)) {
        return;
      }
    }
  }
  auto const run_step = [&](int step, std::string const& op, Expect expect, bool deep) {
    std::string const ctx = base + " step=" + std::to_string(step) + " op=" + op;
    SnapMap const snaps = snapshot(w.db);
    for(Tracked& t : views) {
      if(!verify(w.db, t, snaps, ctx, expect, deep)) {
        return false;
      }
    }
    return true;
  };
  for(int step = 0; step != steps; ++step) {
    std::string const op = w.step();
    if(!run_step(step, op, w.compacted ? Expect::Reset : Expect::Anything, step % 5 == 0)) {
      return;
    }
    if(big && step == 10) {
      Directory top = w.big_add(4100);
      if(!run_step(step, "big add", Expect::Anything, false)) {
        return;
      }
      // More records than a view will list as edits.
      w.db.remove_tree(top);
      if(!run_step(step, "big remove_tree", Expect::Anything, false)) {
        return;
      }
    }
  }
}

// ----------------------------------------------------------------------------
// Small database
// ----------------------------------------------------------------------------

struct Small {
  explicit Small(bool tracked)
      : db(make_info(tracked)) {
    d1 = db.add_directory(
        db.root(),
        RecordProperties("d1").size(0).created(5).accessed(5).modified(5));
    sub = db.add_directory(
        d1,
        RecordProperties("sub").size(0).created(6).accessed(6).modified(6));
    a = db.add_file(
        d1,
        RecordProperties("a").size(10).created(10).accessed(10).modified(10));
    b = db.add_file(
        d1,
        RecordProperties("b").size(20).created(20).accessed(20).modified(20));
    c = db.add_file(
        d1,
        RecordProperties("c").size(30).created(30).accessed(30).modified(30));
    e = db.add_file(
        sub,
        RecordProperties("e").size(40).created(40).accessed(40).modified(40));
    z = db.add_file(
        db.root(),
        RecordProperties("z").size(50).created(50).accessed(50).modified(50));
  }
  Database db;
  Directory d1, sub;
  File a, b, c, e, z;
};

} // namespace

BOOST_AUTO_TEST_SUITE(FsdbView)

// ----------------------------------------------------------------------------
// Filters
// ----------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(filter_terms_validation) {
  BOOST_CHECK_THROW(ViewFilter::terms({"a", ""}), std::invalid_argument);
  std::vector<std::string> terms;
  for(std::size_t i = 0; i != ViewFilter::kMaxTerms; ++i) {
    terms.push_back("t" + std::to_string(i));
  }
  BOOST_TEST(ViewFilter::terms(terms).terms() == terms);
  terms.emplace_back("one more");
  BOOST_CHECK_THROW(ViewFilter::terms(terms), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(filter_regex_validation) {
  BOOST_CHECK_THROW(ViewFilter::regex(""), std::invalid_argument);
  BOOST_CHECK_THROW(ViewFilter::regex("a("), std::invalid_argument);
  ViewFilter const f = ViewFilter::regex("a(b)?");
  BOOST_TEST(f.regex() == "a(b)?");
  BOOST_TEST(f.terms().empty());
  BOOST_TEST(!f.matches_all());
}

BOOST_AUTO_TEST_CASE(filter_matches_all) {
  BOOST_TEST(ViewFilter().matches_all());
  BOOST_TEST(make_filter({}, true, false).matches_all());
  BOOST_TEST(!make_filter({"a"}).matches_all());
  BOOST_TEST(!make_filter({}, false, true, RecordKinds::None).matches_all());
  BOOST_TEST(!make_filter({}, false, true, RecordKinds::Files).matches_all());
  BOOST_TEST(!make_filter({}, false, true, RecordKinds::Directories).matches_all());
}

BOOST_AUTO_TEST_CASE(filter_semantics_on_known_tree) {
  struct Case {
    ViewFilter filter;
    std::set<std::string> names;
  };
  std::vector<Case> const cases = {
      {.filter = make_filter({"foo"}), .names = {"foo.c"}},
      {.filter = make_filter({"foo"}, false, false),
       .names = {"Foo", "Foobar.TXT", "foo.c", "FOO.h"}},
      {.filter = make_filter({"foo"}, true, false),
       .names =
           {"Foo", "bar.txt", "Foobar.TXT", "sub", "baz.c", "foo.c", "FOO.h"}},
      {.filter = make_filter({"Foo"}, true, true),
       .names = {"Foo", "bar.txt", "Foobar.TXT", "sub", "baz.c"}},
      {.filter = make_filter({"foo", "bar"}, true, false),
       .names = {"bar.txt", "Foobar.TXT"}},
      {.filter = make_filter({"foo", "bar"}, false, false), .names = {"Foobar.TXT"}},
      {.filter = make_filter({"src"}, true), .names = {"src", "foo.c", "FOO.h"}},
      {.filter = make_filter({"src"}, false), .names = {"src"}},
      {.filter = make_filter({}, false, true, RecordKinds::None), .names = {}},
      {.filter = make_filter({"foo"}, false, false, RecordKinds::None), .names = {}},
      {.filter = make_filter({}, false, true, RecordKinds::Files),
       .names = {"bar.txt", "Foobar.TXT", "baz.c", "foo.c", "FOO.h", "readme"}},
      {.filter = make_filter({}, false, true, RecordKinds::Directories),
       .names = {"Foo", "sub", "src"}},
      {.filter = make_filter({"o"}, false, true, RecordKinds::Directories),
       .names = {"Foo"}},
      {.filter = make_filter({"sub"}, true, false), .names = {"sub", "baz.c"}},
      {.filter = make_filter({"TXT"}), .names = {"Foobar.TXT"}},
      {.filter = make_filter({"txt"}, false, false),
       .names = {"bar.txt", "Foobar.TXT"}},
      {.filter = make_filter({"zzz"}), .names = {}},
      {.filter = make_filter({"a", "r", "q"}, false, true), .names = {}},
      // Terms with separators are found in paths, with or without paths.
      {.filter = make_filter({"Foo/sub"}), .names = {"sub", "baz.c"}},
      {.filter = make_filter({"Foo/sub"}, true), .names = {"sub", "baz.c"}},
      {.filter = make_filter({"o/b"}), .names = {"bar.txt"}},
      {.filter = make_filter({"/F"}), .names = {"Foobar.TXT", "FOO.h"}},
      {.filter = make_filter({"/F"}, false, false),
       .names = {"Foobar.TXT", "foo.c", "FOO.h"}},
      {.filter = make_filter({"ub/"}), .names = {"baz.c"}},
      {.filter = make_filter({"/"}),
       .names = {"bar.txt", "Foobar.TXT", "sub", "baz.c", "foo.c", "FOO.h"}},
      {.filter = make_filter({"src/foo.c"}), .names = {"foo.c"}},
      {.filter = make_filter({"Foo/sub/baz.c/"}), .names = {}},
      {.filter = make_filter({"sub/x"}), .names = {}},
      // A term on names, without paths, still only matches the record's name.
      {.filter = make_filter({"Foo/", "baz"}), .names = {"baz.c"}},
      {.filter = make_filter({"Foo/", "sub"}), .names = {"sub"}},
      {.filter = make_filter({"Foo/", "sub"}, true), .names = {"sub", "baz.c"}},
      // Expressions, on names unless they have a /.
      {.filter = make_regex("^foo"), .names = {"foo.c"}},
      {.filter = make_regex("^foo", false, false),
       .names = {"Foo", "Foobar.TXT", "foo.c", "FOO.h"}},
      {.filter = make_regex("\\.(c|h)$", false, false),
       .names = {"baz.c", "foo.c", "FOO.h"}},
      {.filter = make_regex("^sub$", true), .names = {"sub", "baz.c"}},
      {.filter = make_regex("^sub$"), .names = {"sub"}},
      {.filter = make_regex("^Foo/[^/]*$"),
       .names = {"bar.txt", "Foobar.TXT", "sub"}},
      {.filter = make_regex("^Foo/[^/]*$", true),
       .names = {"bar.txt", "Foobar.TXT", "sub"}},
      {.filter = make_regex("src/f.*\\.c$"), .names = {"foo.c"}},
      {.filter = make_regex("b.*/"), .names = {"baz.c"}},
      {.filter = make_regex("x|^r"), .names = {"bar.txt", "readme"}},
  };
  for(bool tracked : {false, true}) {
    Database db(make_info(tracked));
    Directory foo = db.add_directory(db.root(), plain_props("Foo"));
    db.add_file(foo, plain_props("bar.txt"));
    db.add_file(foo, plain_props("Foobar.TXT"));
    Directory sub = db.add_directory(foo, plain_props("sub"));
    db.add_file(sub, plain_props("baz.c"));
    Directory src = db.add_directory(db.root(), plain_props("src"));
    db.add_file(src, plain_props("foo.c"));
    db.add_file(src, plain_props("FOO.h"));
    db.add_file(db.root(), plain_props("readme"));
    for(RecordAttribute sort : kSorts) {
      for(Case const& c : cases) {
        BOOST_TEST_CONTEXT(
            "tracked " << tracked << " sort " << static_cast<int>(sort)
                       << " case " << (&c - cases.data())) {
          View v = db.make_view(sort, c.filter);
          BOOST_TEST(names_of(db, v) == c.names, boost::test_tools::per_element());
          BOOST_TEST(v.size() == c.names.size());
          check_view(db, v, sort, c.filter);
          for(Record rec : db.records()) {
            BOOST_TEST(
                c.filter.matches(db, rec) ==
                c.names.contains(std::string(rec.name(db))));
          }
        }
      }
    }
  }
}

// ----------------------------------------------------------------------------
// narrows
// ----------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(narrows_table) {
  using RK = RecordKinds;
  struct Case {
    char const* what;
    ViewFilter next;
    ViewFilter previous;
    bool narrows;
  };
  std::vector<Case> const cases = {
      // Narrowing.
      {.what = "identical",
       .next = make_filter({"foo"}),
       .previous = make_filter({"foo"}),
       .narrows = true},
      {.what = "no terms",
       .next = ViewFilter(),
       .previous = ViewFilter(),
       .narrows = true},
      {.what = "term added",
       .next = make_filter({"foo", "bar"}),
       .previous = make_filter({"foo"}),
       .narrows = true},
      {.what = "term added to none",
       .next = make_filter({"foo"}),
       .previous = ViewFilter(),
       .narrows = true},
      {.what = "term extended",
       .next = make_filter({"foob"}),
       .previous = make_filter({"foo"}),
       .narrows = true},
      {.what = "term extended at the front",
       .next = make_filter({"xfoo"}),
       .previous = make_filter({"foo"}),
       .narrows = true},
      {.what = "term extended in the middle of others",
       .next = make_filter({"bar", "xfoo"}),
       .previous = make_filter({"foo", "bar"}),
       .narrows = true},
      {.what = "previous insensitive, new sensitive",
       .next = make_filter({"FOO"}, false, true),
       .previous = make_filter({"foo"}, false, false),
       .narrows = true},
      {.what = "both insensitive, differing case",
       .next = make_filter({"FOO"}, false, false),
       .previous = make_filter({"foo"}, false, false),
       .narrows = true},
      {.what = "both sensitive",
       .next = make_filter({"foo"}, false, true),
       .previous = make_filter({"foo"}, false, true),
       .narrows = true},
      {.what = "kinds All to Files",
       .next = make_filter({}, false, true, RK::Files),
       .previous = ViewFilter(),
       .narrows = true},
      {.what = "kinds All to Directories",
       .next = make_filter({"a"}, false, true, RK::Directories),
       .previous = make_filter({"a"}),
       .narrows = true},
      {.what = "kinds same",
       .next = make_filter({}, false, true, RK::Files),
       .previous = make_filter({}, false, true, RK::Files),
       .narrows = true},
      {.what = "previous match_paths, new name only",
       .next = make_filter({"foo"}, false),
       .previous = make_filter({"foo"}, true),
       .narrows = true},
      {.what = "both match_paths",
       .next = make_filter({"foob"}, true),
       .previous = make_filter({"foo"}, true),
       .narrows = true},
      {.what = "new match_paths but previous has no terms",
       .next = make_filter({"foo"}, true, true, RK::Files),
       .previous = make_filter({}, false, true, RK::Files),
       .narrows = true},
      {.what = "insensitive to sensitive, previous has no terms",
       .next = make_filter({}, false, false, RK::Files),
       .previous = make_filter({}, false, true, RK::Files),
       .narrows = true},
      // Not narrowing.
      {.what = "term removed",
       .next = make_filter({"foo"}),
       .previous = make_filter({"foo", "bar"}),
       .narrows = false},
      {.what = "all terms removed",
       .next = ViewFilter(),
       .previous = make_filter({"foo"}),
       .narrows = false},
      {.what = "term edited to a part",
       .next = make_filter({"fo"}),
       .previous = make_filter({"foo"}),
       .narrows = false},
      {.what = "term edited to another",
       .next = make_filter({"bar"}),
       .previous = make_filter({"foo"}),
       .narrows = false},
      {.what = "term edited in the middle",
       .next = make_filter({"fxo"}),
       .previous = make_filter({"foo"}),
       .narrows = false},
      {.what = "sensitive to insensitive",
       .next = make_filter({"foo"}, false, false),
       .previous = make_filter({"foo"}, false, true),
       .narrows = false},
      {.what = "insensitive new differing case against sensitive previous",
       .next = make_filter({"FOO"}, false, false),
       .previous = make_filter({"foo"}, false, true),
       .narrows = false},
      {.what = "sensitive new differing case against sensitive previous",
       .next = make_filter({"FOO"}, false, true),
       .previous = make_filter({"foo"}, false, true),
       .narrows = false},
      {.what = "name only to match_paths",
       .next = make_filter({"foo"}, true),
       .previous = make_filter({"foo"}, false),
       .narrows = false},
      {.what = "longer separator term",
       .next = make_filter({"foo/bar"}),
       .previous = make_filter({"o/b"}),
       .narrows = true},
      {.what = "separator term to name term with paths",
       .next = make_filter({"foo/bar"}),
       .previous = make_filter({"foo"}, true),
       .narrows = true},
      {.what = "separator term to name term without paths",
       .next = make_filter({"foo/bar"}),
       .previous = make_filter({"foo"}),
       .narrows = false},
      {.what = "match_paths with a previous separator term",
       .next = make_filter({"foo/bar"}, true),
       .previous = make_filter({"foo/"}),
       .narrows = true},
      {.what = "same expression",
       .next = make_regex("^f.o$"),
       .previous = make_regex("^f.o$"),
       .narrows = true},
      {.what = "same expression, minding case",
       .next = make_regex("^f.o$", false, true),
       .previous = make_regex("^f.o$", false, false),
       .narrows = true},
      {.what = "same expression, no longer minding case",
       .next = make_regex("^f.o$", false, false),
       .previous = make_regex("^f.o$", false, true),
       .narrows = false},
      {.what = "different expression",
       .next = make_regex("^foo$"),
       .previous = make_regex("^f.o$"),
       .narrows = false},
      {.what = "expression to text",
       .next = make_regex("foo"),
       .previous = make_filter({"foo"}),
       .narrows = false},
      {.what = "text to expression",
       .next = make_filter({"foo"}),
       .previous = make_regex("foo"),
       .narrows = false},
      {.what = "expression on names to match_paths",
       .next = make_regex("^foo", true),
       .previous = make_regex("^foo", false),
       .narrows = false},
      {.what = "expression to no terms",
       .next = make_regex("^f.o$"),
       .previous = ViewFilter(),
       .narrows = true},
      {.what = "no terms to expression",
       .next = ViewFilter(),
       .previous = make_regex("^f.o$"),
       .narrows = false},
      {.what = "expression on a path to match_paths",
       .next = make_regex("^foo/", true),
       .previous = make_regex("^foo/", false),
       .narrows = true},
      {.what = "kinds Files to All",
       .next = ViewFilter(),
       .previous = make_filter({}, false, true, RK::Files),
       .narrows = false},
      {.what = "kinds Directories to Files",
       .next = make_filter({}, false, true, RK::Files),
       .previous = make_filter({}, false, true, RK::Directories),
       .narrows = false},
      {.what = "kinds All to Files with fewer terms",
       .next = make_filter({}, false, true, RK::Files),
       .previous = make_filter({"foo"}),
       .narrows = false},
      {.what = "kinds None narrows anything",
       .next = make_filter({}, false, true, RK::None),
       .previous = make_regex("^f.o$"),
       .narrows = true},
      {.what = "kinds None to Files",
       .next = make_filter({}, false, true, RK::Files),
       .previous = make_filter({}, false, true, RK::None),
       .narrows = false},
      {.what = "kinds None to None",
       .next = make_filter({}, false, true, RK::None),
       .previous = make_filter({"foo"}, false, true, RK::None),
       .narrows = true},
  };
  for(Case const& c : cases) {
    BOOST_TEST_CONTEXT(c.what) {
      BOOST_TEST(c.next.narrows(c.previous) == c.narrows);
    }
  }
}

BOOST_AUTO_TEST_CASE(narrows_implies_subset_of_matches) {
  std::mt19937 rng(7);
  World w(false, 11, 30, 170);
  std::vector<std::string> const vocabulary = {
      "f",      "fo", "foo", "Foo",  "oo",    "bar", "BAR",  "ba",
      "src",    "a",  "b",   "_",    "oba",   "txt", ".C",   "1",
      "foobar", "o/", "/b",  "foo/", "Foo/b", "/",   "c/src"};
  std::vector<std::string> const expressions =
      {"^f", "o$", "a.*b", "/b", "^[^/]*/[^/]*$"};
  std::vector<Record> const records = [&] {
    std::vector<Record> out;
    for(Record r : w.db.records()) {
      out.push_back(r);
    }
    return out;
  }();
  std::vector<ViewFilter> filters;
  for(int i = 0; i != 120; ++i) {
    ViewFilter f;
    if(rng() % 3 == 0) {
      f = ViewFilter::regex(expressions[rng() % expressions.size()]);
    }
    else {
      std::vector<std::string> terms(rng() % 3);
      for(std::string& t : terms) {
        t = vocabulary[rng() % vocabulary.size()];
      }
      f = ViewFilter::terms(std::move(terms));
    }
    f.match_paths(rng() % 2).case_sensitive(rng() % 2);
    switch(rng() % 5) {
      case 0:
        f.kinds(RecordKinds::None);
        break;
      case 1:
        f.kinds(RecordKinds::Files);
        break;
      case 2:
        f.kinds(RecordKinds::Directories);
        break;
      default:
        break;
    }
    filters.push_back(f);
  }
  std::vector<std::vector<bool>> matched;
  for(ViewFilter const& f : filters) {
    std::vector<bool> m;
    for(Record r : records) {
      bool const got = f.matches(w.db, r);
      m.push_back(got);
      if(got != reference_matches(w.db, f, r)) {
        BOOST_ERROR("matches disagrees with the reference");
        return;
      }
    }
    matched.push_back(std::move(m));
  }
  std::size_t narrowing_pairs = 0;
  for(std::size_t i = 0; i != filters.size(); ++i) {
    for(std::size_t j = 0; j != filters.size(); ++j) {
      if(!filters[i].narrows(filters[j])) {
        continue;
      }
      ++narrowing_pairs;
      for(std::size_t r = 0; r != records.size(); ++r) {
        if(matched[i][r] && !matched[j][r]) {
          BOOST_ERROR(
              "filter " << i << " narrows " << j << " but matches "
                        << records[r] << " that " << j << " doesn't");
          return;
        }
      }
    }
  }
  // Not vacuous: more than just the filters narrowing themselves.
  BOOST_TEST(narrowing_pairs > filters.size());
}

// ----------------------------------------------------------------------------
// Contents
// ----------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(sort_by_none_throws) {
  Database db;
  BOOST_CHECK_THROW(db.make_view(RecordAttribute::None), std::invalid_argument);
  BOOST_CHECK_THROW(
      db.make_view(RecordAttribute::None, make_filter({"a"})),
      std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(empty_database_views) {
  for(bool tracked : {false, true}) {
    Database db(make_info(tracked));
    for(RecordAttribute sort : kSorts) {
      View v = db.make_view(sort);
      BOOST_TEST(v.valid());
      BOOST_TEST(v.empty());
      BOOST_TEST(v.begin() == v.end());
      BOOST_TEST(v.sort_attribute() == sort);
      View f = db.make_view(sort, make_filter({"a"}));
      BOOST_TEST(f.valid());
      BOOST_TEST(f.empty());
    }
  }
}

BOOST_AUTO_TEST_CASE(contents_match_filter_and_order) {
  std::vector<std::optional<ViewFilter>> const filters = {
      std::nullopt,
      ViewFilter(),
      make_filter({}, true, false),
      make_filter({"foo"}),
      make_filter({"foo", "bar"}, true, false),
      make_filter({"a"}, false, false, RecordKinds::Files),
      make_filter({"src"}, true, true, RecordKinds::Directories),
      make_filter({"Foo"}, true, true),
      make_filter({}, false, true, RecordKinds::Files),
      make_filter({}, false, true, RecordKinds::Directories),
      make_filter({"test", "oba", "_1"}, true, false),
      make_filter({"nothing matches this"}),
  };
  for(bool tracked : {false, true}) {
    World w(tracked, 5, 40, 260);
    for(auto const& filter : filters) {
      if(filter) {
        for(Record rec : w.db.records()) {
          if(filter->matches(w.db, rec) != reference_matches(w.db, *filter, rec)) {
            BOOST_ERROR("matches disagrees with the reference for " << rec);
            break;
          }
        }
      }
      for(RecordAttribute sort : kSorts) {
        BOOST_TEST_CONTEXT(
            "tracked " << tracked << " sort " << static_cast<int>(sort)
                       << " filter " << (&filter - filters.data())) {
          View v = w.db.make_view(sort, filter);
          BOOST_REQUIRE(v.valid());
          BOOST_TEST(v.sort_attribute() == sort);
          check_view(w.db, v, sort, filter);
          check_view(w.db, v, sort, filter, false);
          bool const effective = filter && !filter->matches_all();
          BOOST_TEST((v.filter() != nullptr) == effective);
          if(effective) {
            BOOST_TEST(*v.filter() == *filter);
          }
        }
      }
    }
  }
}

BOOST_AUTO_TEST_CASE(size_view_with_and_without_ordinal_agree) {
  // The same filtered view built by find_records and by the matcher.
  World tracked(true, 21, 40, 260);
  World untracked(false, 21, 40, 260);
  std::vector<ViewFilter> const filters = {
      make_filter({"foo"}),
      make_filter({"foo", "bar"}, true, false),
      make_filter({"src"}, true, false, RecordKinds::Directories),
      make_filter({"A"}, false, false, RecordKinds::Files)};
  for(ViewFilter const& f : filters) {
    View a = tracked.db.make_view(RecordAttribute::Size, f);
    View b = untracked.db.make_view(RecordAttribute::Size, f);
    BOOST_TEST(a.size() == b.size());
    BOOST_TEST(!a.is_alias());
    BOOST_TEST(!b.is_alias());
    check_view(tracked.db, a, RecordAttribute::Size, f);
    check_view(untracked.db, b, RecordAttribute::Size, f);
    std::vector<std::string> pa;
    std::vector<std::string> pb;
    for(Record r : a) {
      pa.push_back(r.path(tracked.db).string());
    }
    for(Record r : b) {
      pb.push_back(r.path(untracked.db).string());
    }
    BOOST_TEST(pa == pb);
  }
}

// ----------------------------------------------------------------------------
// Aliasing
// ----------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(aliasing) {
  for(bool tracked : {false, true}) {
    Small s(tracked);
    for(RecordAttribute sort : kSorts) {
      bool const active = tracked || sort == RecordAttribute::Path;
      BOOST_TEST_CONTEXT(
          "tracked " << tracked << " sort " << static_cast<int>(sort)) {
        BOOST_TEST(s.db.make_view(sort).is_alias() == active);
        BOOST_TEST(s.db.make_view(sort, std::nullopt).is_alias() == active);
        View all = s.db.make_view(sort, make_filter({}, true, false));
        BOOST_TEST(all.is_alias() == active);
        BOOST_TEST(all.filter() == nullptr);
        BOOST_TEST(!s.db.make_view(sort, make_filter({"a"})).is_alias());
        BOOST_TEST(
            !s.db.make_view(sort, make_filter({}, false, true, RecordKinds::Files))
                 .is_alias());
      }
    }
  }
  Database db(make_info(false));
  BOOST_TEST(db.ordinal(RecordAttribute::Path).active());
  BOOST_TEST(!db.ordinal(RecordAttribute::Name).active());
}

BOOST_AUTO_TEST_CASE(untracking_an_aliased_ordinal_keeps_the_view) {
  for(RecordAttribute sort :
      {RecordAttribute::Name, RecordAttribute::Size, RecordAttribute::CreatedDate}) {
    World w(true, 3, 20, 100);
    View v = w.db.make_view(sort);
    View other = w.db.make_view(RecordAttribute::ModifiedDate);
    View path = w.db.make_view(RecordAttribute::Path);
    BOOST_REQUIRE(v.is_alias());
    BOOST_REQUIRE(other.is_alias());
    std::vector<Record> const before(v.begin(), v.end());
    v.take_changes();

    w.db.untrack_ordinal(sort);

    BOOST_TEST(!v.is_alias());
    BOOST_TEST(v.valid());
    BOOST_TEST(other.is_alias());
    BOOST_TEST(path.is_alias());
    BOOST_TEST(std::vector<Record>(v.begin(), v.end()) == before);
    BOOST_TEST(v.take_changes().empty());

    // It keeps updating from its own records.
    Tracked t(w.db, "v", sort, std::nullopt, false);
    SnapMap snaps = snapshot(w.db);
    t.reload(snaps);
    for(int i = 0; i != 60; ++i) {
      std::string const op = w.step();
      snaps = snapshot(w.db);
      if(!verify(
             w.db,
             t,
             snaps,
             "untracked step " + std::to_string(i) + " " + op,
             w.compacted ? Expect::Reset : Expect::Anything,
             false)) {
        break;
      }
    }
    // The view made before untracking, which is now its own copy.
    BOOST_TEST(v.valid());
    BOOST_TEST(
        view_difference(v, expected_records(w.db, sort, std::nullopt)).empty());
    BOOST_TEST(!v.is_alias());
  }
}

BOOST_AUTO_TEST_CASE(untrack_all_ordinals_keeps_every_view) {
  World w(true, 8, 20, 100);
  std::vector<View> views;
  views.reserve(kSorts.size());
  for(RecordAttribute sort : kSorts) {
    views.push_back(w.db.make_view(sort));
  }
  w.db.untrack_all_ordinals();
  for(std::size_t i = 0; i != views.size(); ++i) {
    BOOST_TEST_CONTEXT("sort " << i) {
      BOOST_TEST(views[i].valid());
      // Only the path ordinal remains.
      BOOST_TEST(views[i].is_alias() == (kSorts[i] == RecordAttribute::Path));
      check_view(w.db, views[i], kSorts[i], std::nullopt);
    }
  }
  w.add_file_random();
  for(std::size_t i = 0; i != views.size(); ++i) {
    check_view(w.db, views[i], kSorts[i], std::nullopt);
  }
}

// ----------------------------------------------------------------------------
// refine_view
// ----------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(refine_equals_make) {
  struct Pair {
    std::optional<ViewFilter> from;
    ViewFilter to;
  };
  std::vector<Pair> const pairs = {
      {.from = std::nullopt, .to = make_filter({"foo"})},
      {.from = std::nullopt, .to = make_filter({}, false, true, RecordKinds::Files)},
      {.from = make_filter({"foo"}), .to = make_filter({"foo", "bar"})},
      {.from = make_filter({"foo"}), .to = make_filter({"foob"})},
      {.from = make_filter({"foo"}, false, false), .to = make_filter({"Foo"})},
      {.from = make_filter({"o"}, true), .to = make_filter({"o"}, false)},
      {.from = make_filter({"o"}),
       .to = make_filter({"o"}, false, true, RecordKinds::Files)},
      {.from = make_filter({"a"}, true, false),
       .to = make_filter({"a", "src"}, true, false)},
      {.from = make_filter({"foo"}), .to = make_filter({"foo"})},
      {.from = make_filter({"zzzz"}), .to = make_filter({"zzzz1"})},
  };
  for(bool tracked : {false, true}) {
    World w(tracked, 13, 40, 260);
    for(RecordAttribute sort : kSorts) {
      for(Pair const& p : pairs) {
        BOOST_TEST_CONTEXT(
            "tracked " << tracked << " sort " << static_cast<int>(sort)
                       << " pair " << (&p - pairs.data())) {
          View from = w.db.make_view(sort, p.from);
          View refined = refine(w.db, from, p.to);
          View made = w.db.make_view(sort, p.to);
          BOOST_TEST(refined.valid());
          BOOST_TEST(refined.sort_attribute() == sort);
          BOOST_TEST(!refined.is_alias());
          BOOST_TEST(refined.size() == made.size());
          BOOST_TEST(std::ranges::equal(refined, made));
          BOOST_REQUIRE(refined.filter());
          BOOST_TEST(*refined.filter() == p.to);
          // The source is untouched.
          check_view(w.db, from, sort, p.from);
        }
      }
    }
  }
}

BOOST_AUTO_TEST_CASE(refine_with_no_restriction_aliases) {
  World w(true, 2, 10, 50);
  View from = w.db.make_view(RecordAttribute::Name);
  View refined = refine(w.db, from, ViewFilter());
  BOOST_TEST(refined.is_alias());
  BOOST_TEST(refined.filter() == nullptr);
  check_view(w.db, refined, RecordAttribute::Name, std::nullopt);
}

BOOST_AUTO_TEST_CASE(refine_throws_when_not_narrowing) {
  World w(false, 4, 10, 50);
  for(RecordAttribute sort : {RecordAttribute::Name, RecordAttribute::Path}) {
    View from = w.db.make_view(sort, make_filter({"foo", "bar"}, false, true));
    BOOST_CHECK_THROW(refine(w.db, from, ViewFilter()), std::invalid_argument);
    BOOST_CHECK_THROW(refine(w.db, from, make_filter({"foo"})), std::invalid_argument);
    BOOST_CHECK_THROW(
        refine(w.db, from, make_filter({"fo", "bar"})),
        std::invalid_argument);
    BOOST_CHECK_THROW(
        refine(w.db, from, make_filter({"foo", "bar"}, false, false)),
        std::invalid_argument);
    BOOST_CHECK_THROW(
        refine(w.db, from, make_filter({"foo", "bar"}, true)),
        std::invalid_argument);
    View files = w.db.make_view(
        sort,
        make_filter({}, false, true, RecordKinds::Files));
    BOOST_CHECK_THROW(refine(w.db, files, ViewFilter()), std::invalid_argument);
    BOOST_CHECK_THROW(
        refine(w.db, files, make_filter({}, false, true, RecordKinds::Directories)),
        std::invalid_argument);
    // The view that was refined from is unharmed.
    BOOST_TEST(from.valid());
  }
}

BOOST_AUTO_TEST_CASE(refined_view_keeps_updating) {
  for(bool tracked : {false, true}) {
    World w(tracked, 17, 30, 200);
    View from = w.db.make_view(RecordAttribute::Size, make_filter({"o"}, true, false));
    Tracked t(
        w.db,
        "refined",
        RecordAttribute::Size,
        make_filter({"o", "ba"}, true, false),
        tracked);
    t.view = refine(w.db, from, *t.filter);
    SnapMap snaps = snapshot(w.db);
    t.reload(snaps);
    for(int i = 0; i != 80; ++i) {
      std::string const op = w.step();
      snaps = snapshot(w.db);
      if(!verify(
             w.db,
             t,
             snaps,
             "refined step " + std::to_string(i) + " " + op,
             w.compacted ? Expect::Reset : Expect::Anything,
             false)) {
        break;
      }
    }
  }
}

// ----------------------------------------------------------------------------
// Edits
// ----------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(set_attribute_updates_in_place) {
  for(bool tracked : {false, true}) {
    Small s(tracked);
    View name = s.db.make_view(RecordAttribute::Name);
    View filtered = s.db.make_view(RecordAttribute::Name, make_filter({"b"}));
    View size = s.db.make_view(RecordAttribute::Size);
    BOOST_REQUIRE(name.position(s.b));
    std::size_t const at = *name.position(s.b);
    std::size_t const fat = *filtered.position(s.b);
    std::size_t const sat = *size.position(s.b);
    BOOST_TEST(name.take_changes().empty());

    s.db.set_size(s.b, 12345);
    BOOST_TEST(name.take_changes().edits == edits({{Kind::Updated, at}}));
    BOOST_TEST(filtered.take_changes().edits == edits({{Kind::Updated, fat}}));
    // The size view moves it.
    ViewChanges const moved = size.take_changes();
    BOOST_TEST(!moved.reset);
    BOOST_TEST(!moved.edits.empty());
    BOOST_TEST(*size.position(s.b) == size.size() - 1);
    (void)sat;

    s.db.set_modified(s.b, 99);
    s.db.set_created(s.b, 98);
    s.db.set_accessed(s.b, 97);
    ViewChanges const c = name.take_changes();
    BOOST_TEST(
        c.edits == (std::vector<ViewEdit>{
                       {Kind::Updated, at},
                       {Kind::Updated, at},
                       {Kind::Updated, at}}),
        boost::test_tools::per_element());

    // A directory.
    std::size_t const dat = *name.position(s.d1);
    s.db.set_modified(s.d1, 1234);
    BOOST_TEST(name.take_changes().edits == edits({{Kind::Updated, dat}}));
  }
}

BOOST_AUTO_TEST_CASE(directory_rename_updates_descendants) {
  for(bool tracked : {false, true}) {
    Small s(tracked);
    std::vector<Record> const below = {s.d1, s.sub, s.a, s.b, s.c, s.e};

    // In size order nothing moves, so every record below is just updated.
    {
      View v = s.db.make_view(RecordAttribute::Size);
      std::multiset<std::size_t> expected;
      for(Record r : below) {
        expected.insert(*v.position(r));
      }
      s.db.rename(s.d1, "zzz");
      ViewChanges const c = v.take_changes();
      BOOST_TEST(!c.reset);
      std::multiset<std::size_t> got;
      for(ViewEdit const& e : c.edits) {
        BOOST_TEST(e.kind == Kind::Updated);
        got.insert(e.position);
      }
      BOOST_TEST(got == expected, boost::test_tools::per_element());
      s.db.rename(s.d1, "d1");
    }

    // In name order the directory moves, and what's below has new paths.
    {
      Tracked t(s.db, "name", RecordAttribute::Name, std::nullopt, tracked);
      SnapMap snaps = snapshot(s.db);
      t.reload(snaps);
      s.db.rename(s.d1, "zzz");
      snaps = snapshot(s.db);
      // Before verify consumes the changes, look at them.
      ViewChanges c = t.view.take_changes();
      // Only the directory moves: what's below it keeps its place in name
      // order and is reported as updated.
      int removed = 0;
      int inserted = 0;
      for(ViewEdit const& e : c.edits) {
        removed += e.kind == Kind::Removed;
        inserted += e.kind == Kind::Inserted;
      }
      BOOST_TEST(removed == 1);
      BOOST_TEST(inserted == 1);
      BOOST_TEST(!c.reset);
      // Replay them by hand.
      for(ViewEdit const& e : c.edits) {
        switch(e.kind) {
          case Kind::Removed:
            t.shadow.erase(
                t.shadow.begin() + static_cast<std::ptrdiff_t>(e.position));
            break;
          case Kind::Inserted:
            t.shadow.insert(
                t.shadow.begin() + static_cast<std::ptrdiff_t>(e.position),
                Entry{.rec = Record(), .snap = Snap(), .fresh = true, .updated = false});
            break;
          case Kind::Updated:
            t.shadow[e.position].updated = true;
            break;
        }
      }
      BOOST_REQUIRE(t.shadow.size() == t.view.size());
      for(std::size_t i = 0; i != t.shadow.size(); ++i) {
        Entry const& en = t.shadow[i];
        if(en.fresh) {
          continue;
        }
        BOOST_TEST(en.rec == t.view[i]);
        // Everything whose path changed was reported.
        if(snaps.at(en.rec) != en.snap) {
          BOOST_TEST(en.updated);
        }
      }
      // And the directory is among those put back.
      BOOST_TEST(t.shadow[*t.view.position(s.d1)].fresh);
    }
  }
}

BOOST_AUTO_TEST_CASE(edits_that_touch_no_member_are_empty) {
  for(bool tracked : {false, true}) {
    Small s(tracked);
    for(RecordAttribute sort : kSorts) {
      BOOST_TEST_CONTEXT(
          "tracked " << tracked << " sort " << static_cast<int>(sort)) {
        // Matches only a, and with paths, nothing under d1 other than a.
        View v = s.db.make_view(sort, make_filter({"a"}));
        BOOST_REQUIRE_EQUAL(v.size(), 1u);
        BOOST_TEST(v.take_changes().empty());
        s.db.set_size(s.b, 7);
        s.db.set_modified(s.c, 7);
        s.db.set_created(s.z, 7);
        s.db.set_accessed(s.sub, 7);
        s.db.set_size(s.d1, 7);
        BOOST_TEST(v.take_changes().empty());
        // Names that still don't match.
        s.db.rename(s.b, "bb");
        s.db.rename(s.sub, "sub2");
        s.db.rename(s.b, "b");
        BOOST_TEST(v.take_changes().empty());
        Directory other = s.db.add_directory(s.d1, plain_props("other"));
        File x = s.db.add_file(other, plain_props("x"));
        s.db.move(x, s.d1);
        s.db.move(other, s.db.root());
        s.db.remove(x);
        s.db.remove(other);
        BOOST_TEST(v.take_changes().empty());
      }
    }
  }
}

BOOST_AUTO_TEST_CASE(rename_into_and_out_of_a_filter) {
  for(bool tracked : {false, true}) {
    Small s(tracked);
    View v = s.db.make_view(RecordAttribute::Name, make_filter({"q"}));
    BOOST_TEST(v.empty());
    s.db.rename(s.c, "q");
    BOOST_TEST(v.take_changes().edits == edits({{Kind::Inserted, 0}}));
    BOOST_TEST(v.size() == 1u);
    s.db.rename(s.a, "aq");
    BOOST_TEST(v.take_changes().edits == edits({{Kind::Inserted, 0}}));
    BOOST_TEST(v.position(s.a).value_or(99) == 0u);
    s.db.rename(s.a, "a");
    BOOST_TEST(v.take_changes().edits == edits({{Kind::Removed, 0}}));
    s.db.rename(s.c, "c");
    BOOST_TEST(v.take_changes().edits == edits({{Kind::Removed, 0}}));
    BOOST_TEST(v.empty());
  }
}

BOOST_AUTO_TEST_CASE(add_and_remove_report_positions) {
  for(bool tracked : {false, true}) {
    Small s(tracked);
    View v = s.db.make_view(RecordAttribute::Name);
    // Names: a b c d1 e sub z
    File m = s.db.add_file(s.d1, plain_props("bm"));
    BOOST_TEST(v.take_changes().edits == edits({{Kind::Inserted, 2}}));
    BOOST_TEST(*v.position(m) == 2u);
    s.db.remove(m);
    BOOST_TEST(v.take_changes().edits == edits({{Kind::Removed, 2}}));
    s.db.remove_tree(s.d1);
    ViewChanges const c = v.take_changes();
    BOOST_TEST(!c.reset);
    std::size_t removed = 0;
    for(ViewEdit const& e : c.edits) {
      removed += e.kind == Kind::Removed;
    }
    BOOST_TEST(removed == 6u);
    BOOST_TEST(v.size() == 1u);
  }
}

BOOST_AUTO_TEST_CASE(compact_resets_views) {
  for(bool tracked : {false, true}) {
    Small s(tracked);
    View v = s.db.make_view(RecordAttribute::Size);
    View f = s.db.make_view(RecordAttribute::Name, make_filter({"e"}));
    s.db.remove(s.a);
    s.db.remove(s.b);
    v.take_changes();
    f.take_changes();
    s.db.compact();
    BOOST_TEST(v.take_changes().reset);
    BOOST_TEST(f.take_changes().reset);
    BOOST_TEST(v.valid());
    check_view(s.db, v, RecordAttribute::Size, std::nullopt);
    check_view(s.db, f, RecordAttribute::Name, make_filter({"e"}));
    BOOST_TEST(v.take_changes().empty());
  }
}

BOOST_AUTO_TEST_CASE(many_edits_become_a_reset) {
  for(bool tracked : {false, true}) {
    World w(tracked, 31, 10, 20);
    View v = w.db.make_view(RecordAttribute::Name);
    View f = w.db.make_view(RecordAttribute::Size, make_filter({"foo"}, false, false));
    World& wr = w;
    Directory top = wr.big_add(4100);
    ViewChanges const c = v.take_changes();
    BOOST_TEST(c.reset);
    BOOST_TEST(c.edits.empty());
    check_view(w.db, v, RecordAttribute::Name, std::nullopt);
    check_view(w.db, f, RecordAttribute::Size, make_filter({"foo"}, false, false));
    w.db.remove_tree(top);
    BOOST_TEST(v.take_changes().reset);
    check_view(w.db, v, RecordAttribute::Name, std::nullopt);
    check_view(w.db, f, RecordAttribute::Size, make_filter({"foo"}, false, false));
  }
}

BOOST_AUTO_TEST_CASE(random_edits_match_model) {
  // Several seeds, each with and without the optional ordinals.
  for(unsigned seed = 1; seed <= kSeeds; ++seed) {
    run_model(false, seed, kSteps, false);
    run_model(true, seed + 100, kSteps, seed == 2);
  }
}

// ----------------------------------------------------------------------------
// Lifetime and position
// ----------------------------------------------------------------------------

// ----------------------------------------------------------------------------
// Preparing and making
// ----------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(prepare_then_make) {
  for(bool tracked : {false, true}) {
    Small s(tracked);
    Database const& reader = s.db;
    PreparedView prepared = reader.prepare_view(
        RecordAttribute::Size,
        make_filter({"b"}));
    View made = s.db.make_view(std::move(prepared));
    View direct = s.db.make_view(RecordAttribute::Size, make_filter({"b"}));
    BOOST_TEST(
        std::vector<Record>(made.begin(), made.end()) ==
        std::vector<Record>(direct.begin(), direct.end()));
    // And it's kept up to date from then on.
    File added = s.db.add_file(
        s.d1,
        RecordProperties("bb").size(1).created(1).accessed(1).modified(1));
    BOOST_TEST(made.position(added).has_value());
    BOOST_TEST(made.take_changes().edits.size() == 1u);
  }
}

BOOST_AUTO_TEST_CASE(make_throws_for_another_database) {
  Small a(false);
  Small b(false);
  PreparedView prepared = a.db.prepare_view(RecordAttribute::Name);
  BOOST_CHECK_THROW(b.db.make_view(std::move(prepared)), std::logic_error);
}

BOOST_AUTO_TEST_CASE(several_prepared_views_can_be_made) {
  Small s(true);
  PreparedView p1 = s.db.prepare_view(RecordAttribute::Path);
  PreparedView p2 = s.db.prepare_view(RecordAttribute::Size, make_filter({"a"}));
  View v = s.db.make_view(std::move(p1));
  PreparedView p3 = s.db.prepare_refined_view(v, make_filter({"a"}));
  View v2 = s.db.make_view(std::move(p2));
  View v3 = s.db.make_view(std::move(p3));
  BOOST_TEST(v2.valid());
  BOOST_TEST(v3.valid());
}

BOOST_AUTO_TEST_CASE(unmade_prepared_view_is_not_registered) {
  // The database asserts that no observers are left when it's destroyed.
  Small s(true);
  {
    PreparedView prepared = s.db.prepare_view(
        RecordAttribute::Name,
        make_filter({"a"}));
    s.db.add_file(
        s.d1,
        RecordProperties("ax").size(1).created(1).accessed(1).modified(1));
  }
  PreparedView kept = s.db.prepare_view(RecordAttribute::Name);
}

BOOST_AUTO_TEST_CASE(default_view) {
  View v;
  BOOST_TEST(!v.valid());
  BOOST_TEST(v.empty());
  BOOST_TEST(v.empty());
  BOOST_TEST(v.begin() == v.end());
  BOOST_TEST(v.filter() == nullptr);
  BOOST_TEST(!v.is_alias());
  BOOST_TEST(!v.position(Record()));
  BOOST_TEST(v.take_changes().empty());
  BOOST_CHECK_THROW(v.sort_attribute(), std::logic_error);
}

BOOST_AUTO_TEST_CASE(move_keeps_updating) {
  for(bool tracked : {false, true}) {
    Small s(tracked);
    View a = s.db.make_view(RecordAttribute::Name);
    View filtered = s.db.make_view(RecordAttribute::Name, make_filter({"q"}));
    View b(std::move(a));
    // NOLINTNEXTLINE(bugprone-use-after-move): checks the moved-from state
    BOOST_TEST(!a.valid());
    BOOST_TEST(a.empty());
    BOOST_TEST(a.begin() == a.end());
    BOOST_TEST(a.take_changes().empty());
    BOOST_REQUIRE(b.valid());
    View f2(std::move(filtered));
    std::size_t const before = b.size();
    s.db.add_file(s.d1, plain_props("q"));
    BOOST_TEST(b.size() == before + 1);
    BOOST_TEST(f2.size() == 1u);
    BOOST_TEST(b.take_changes().edits.size() == 1u);
    BOOST_TEST(f2.take_changes().edits == edits({{Kind::Inserted, 0}}));
    check_view(s.db, b, RecordAttribute::Name, std::nullopt);

    // Through a container, which moves its views.
    std::vector<View> views;
    for(int i = 0; i != 20; ++i) {
      views.push_back(s.db.make_view(RecordAttribute::Size));
    }
    s.db.add_file(s.d1, plain_props("another"));
    for(View& v : views) {
      BOOST_TEST(v.take_changes().edits.size() == 1u);
      check_view(s.db, v, RecordAttribute::Size, std::nullopt);
    }
  }
}

BOOST_AUTO_TEST_CASE(move_assignment_unregisters_the_old_state) {
  for(bool tracked : {false, true}) {
    Small s(tracked);
    View a = s.db.make_view(RecordAttribute::Name);
    View b = s.db.make_view(RecordAttribute::Size, make_filter({"a"}));
    b = std::move(a);
    // NOLINTNEXTLINE(bugprone-use-after-move): checks the moved-from state
    BOOST_TEST(!a.valid());
    BOOST_REQUIRE(b.valid());
    BOOST_TEST(b.sort_attribute() == RecordAttribute::Name);
    BOOST_TEST(b.filter() == nullptr);
    s.db.add_file(s.d1, plain_props("new"));
    s.db.set_size(s.a, 3);
    check_view(s.db, b, RecordAttribute::Name, std::nullopt);
    // Assigning a view to itself through a temporary of the same database.
    b = s.db.make_view(RecordAttribute::Path);
    BOOST_TEST(b.sort_attribute() == RecordAttribute::Path);
    s.db.remove(s.z);
    check_view(s.db, b, RecordAttribute::Path, std::nullopt);
    // Moved-from views can be assigned to.
    a = s.db.make_view(RecordAttribute::Size);
    BOOST_TEST(a.valid());
    check_view(s.db, a, RecordAttribute::Size, std::nullopt);
    // The database is destroyed after the views and mustn't find observers.
  }
}

BOOST_AUTO_TEST_CASE(replacing_the_database_invalidates_views) {
  for(bool tracked : {false, true}) {
    Small s(tracked);
    View all = s.db.make_view(RecordAttribute::Name);
    View filtered = s.db.make_view(RecordAttribute::Size, make_filter({"a"}));
    View path = s.db.make_view(RecordAttribute::Path);
    BOOST_REQUIRE(!all.empty());
    all.take_changes();
    filtered.take_changes();
    path.take_changes();

    s.db = Database(make_info(tracked));

    for(View* v : {&all, &filtered, &path}) {
      BOOST_TEST(!v->valid());
      BOOST_TEST(v->empty());
      BOOST_TEST(v->empty());
      BOOST_TEST(v->begin() == v->end());
      BOOST_TEST(!v->is_alias());
      BOOST_CHECK_THROW(v->sort_attribute(), std::logic_error);
      BOOST_TEST(!v->position(Record(s.a)));
      ViewChanges const c = v->take_changes();
      BOOST_TEST(c.reset);
      BOOST_TEST(c.edits.empty());
      BOOST_TEST(v->take_changes().empty());
    }
    // They stay empty as the new database fills.
    s.db.add_file(s.db.root(), plain_props("a"));
    BOOST_TEST(all.empty());
    BOOST_TEST(!all.valid());
    BOOST_TEST(all.take_changes().empty());
    // Views can be made of the new database and assigned over the old.
    all = s.db.make_view(RecordAttribute::Name);
    BOOST_TEST(all.valid());
    BOOST_TEST(all.size() == 1u);
  }
}

BOOST_AUTO_TEST_CASE(replacing_the_database_with_a_loaded_one_leaves_source_views_invalid) {
  Database target(make_info(false));
  Database source(make_info(false));
  source.add_file(source.root(), plain_props("x"));
  View v = source.make_view(RecordAttribute::Name);
  BOOST_REQUIRE(v.valid());
  target = std::move(source);
  BOOST_TEST(!v.valid());
  BOOST_TEST(v.take_changes().reset);
}

BOOST_AUTO_TEST_CASE(position_of_records) {
  for(bool tracked : {false, true}) {
    World w(tracked, 9, 30, 200);
    std::vector<std::optional<ViewFilter>> const filters = {
        std::nullopt,
        make_filter({"foo"}),
        make_filter({"a"}, true, false, RecordKinds::Files)};
    for(RecordAttribute sort : kSorts) {
      for(auto const& filter : filters) {
        View v = w.db.make_view(sort, filter);
        std::set<Record> members;
        std::size_t i = 0;
        for(Record rec : v) {
          members.insert(rec);
          auto at = v.position(rec);
          BOOST_REQUIRE(at.has_value());
          BOOST_TEST(*at == i);
          ++i;
        }
        for(Record rec : w.db.records()) {
          if(!members.contains(rec)) {
            BOOST_TEST(!v.position(rec).has_value());
          }
        }
        BOOST_TEST(!v.position(Record()));
        BOOST_TEST(!v.position(File()));
        BOOST_TEST(!v.position(Directory()));
      }
    }
  }
}

BOOST_AUTO_TEST_SUITE_END()
