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

#include <iterator>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include "fsdb/Algorithm.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"

namespace {

// root
//   a/
//     b/
//       y.txt  size 30, modified 50
//       z.txt  size 20, modified 300
//     x.txt    size 10, modified 100
//   c/
//     w.txt    size 5,  modified 200
//   top.txt    size 40, modified 10
struct SmallTree {
  explicit SmallTree(fsdb::DatabaseCreationInfo const& info)
      : db(info) {
    auto const root = db.root();
    auto const props =
        [](char const* name, std::uint64_t size, std::time_t modified) {
          return fsdb::RecordProperties(name).size(size).modified(modified);
        };
    a = db.add_directory(root, props("a", 100, 1));
    b = db.add_directory(a, props("b", 50, 2));
    c = db.add_directory(root, props("c", 5, 3));
    y = db.add_file(b, props("y.txt", 30, 50));
    z = db.add_file(b, props("z.txt", 20, 300));
    x = db.add_file(a, props("x.txt", 10, 100));
    w = db.add_file(c, props("w.txt", 5, 200));
    top = db.add_file(root, props("top.txt", 40, 10));
  }

  static fsdb::DatabaseCreationInfo files_only() {
    fsdb::DatabaseCreationInfo info;
    info.include_file_size(true).include_file_modified(true);
    return info;
  }

  fsdb::Record ref(fsdb::File id) const {
    return id;
  }
  fsdb::Record ref(fsdb::Directory id) const {
    return id;
  }

  fsdb::Database db;
  fsdb::Directory a, b, c;
  fsdb::File x, y, z, w, top;
};

std::vector<std::string> names(
    fsdb::Database const& db,
    std::vector<fsdb::Record> const& records) {
  std::vector<std::string> result;
  result.reserve(records.size());
  for(fsdb::Record rec : records) {
    result.emplace_back(rec.name(db));
  }
  return result;
}

std::set<std::string> name_set(
    fsdb::Database const& db,
    std::vector<fsdb::Record> const& records) {
  auto list = names(db, records);
  return {list.begin(), list.end()};
}

template <typename ForEach>
std::vector<fsdb::Record> collect(ForEach&& for_each) {
  std::vector<fsdb::Record> result;
  for_each([&](fsdb::Record rec) { result.push_back(rec); });
  return result;
}

using Names = std::vector<std::string>;
using NameSet = std::set<std::string>;

} // namespace

BOOST_AUTO_TEST_SUITE(Algorithm)

BOOST_AUTO_TEST_CASE(for_each_descendant_is_in_path_order) {
  SmallTree t(SmallTree::files_only());
  auto const of = [&](fsdb::Directory dir) {
    return names(t.db, collect([&](auto fn) {
                   fsdb::for_each_descendant(t.db, dir, fn);
                 }));
  };
  BOOST_TEST(
      of(t.a) == (Names{"b", "y.txt", "z.txt", "x.txt"}),
      boost::test_tools::per_element());
  BOOST_TEST(of(t.c) == (Names{"w.txt"}), boost::test_tools::per_element());
  BOOST_TEST(
      of(t.db.root()) ==
          (Names{"a", "b", "y.txt", "z.txt", "x.txt", "c", "w.txt", "top.txt"}),
      boost::test_tools::per_element());
}

BOOST_AUTO_TEST_CASE(for_each_child_and_sibling) {
  SmallTree t(SmallTree::files_only());
  auto const children = [&](fsdb::Directory dir) {
    return collect([&](auto fn) { fsdb::for_each_child(t.db, dir, fn); });
  };
  auto const siblings = [&](fsdb::Record rec) {
    return collect([&](auto fn) { fsdb::for_each_sibling(t.db, rec, fn); });
  };
  BOOST_TEST(
      names(t.db, children(t.a)) == (Names{"b", "x.txt"}),
      boost::test_tools::per_element());
  BOOST_TEST(
      names(t.db, children(t.b)) == (Names{"y.txt", "z.txt"}),
      boost::test_tools::per_element());
  BOOST_TEST(
      name_set(t.db, children(t.db.root())) == (NameSet{"a", "c", "top.txt"}));
  BOOST_TEST(
      names(t.db, siblings(t.ref(t.x))) == (Names{"b"}),
      boost::test_tools::per_element());
  BOOST_TEST(
      names(t.db, siblings(t.ref(t.y))) == (Names{"z.txt"}),
      boost::test_tools::per_element());
  BOOST_TEST(name_set(t.db, siblings(t.ref(t.top))) == (NameSet{"a", "c"}));
  BOOST_TEST(siblings(t.ref(t.w)).empty());
}

BOOST_AUTO_TEST_CASE(ancestors_and_depth) {
  SmallTree t(SmallTree::files_only());
  auto const ancestors = [&](fsdb::Record rec) {
    return collect([&](auto fn) { fsdb::for_each_ancestor(t.db, rec, fn); });
  };
  BOOST_TEST(
      names(t.db, ancestors(t.ref(t.y))) == (Names{"b", "a"}),
      boost::test_tools::per_element());
  BOOST_TEST(ancestors(t.ref(t.top)).empty());

  BOOST_TEST(fsdb::depth(t.db, t.ref(t.y)) == 2u);
  BOOST_TEST(fsdb::depth(t.db, t.ref(t.b)) == 1u);
  BOOST_TEST(fsdb::depth(t.db, t.ref(t.a)) == 0u);
  BOOST_TEST(fsdb::depth(t.db, t.ref(t.top)) == 0u);
}

BOOST_AUTO_TEST_CASE(ancestor_ranges) {
  SmallTree t(SmallTree::files_only());

  std::vector<fsdb::Directory> found_ancestors;
  for(fsdb::Directory dir : fsdb::ancestors(t.db, t.ref(t.y))) {
    found_ancestors.push_back(dir);
  }
  BOOST_TEST((found_ancestors == std::vector<fsdb::Directory>{t.b, t.a}));

  BOOST_TEST(fsdb::ancestors(t.db, t.ref(t.top)).empty());
  BOOST_TEST(fsdb::ancestors(t.db, t.ref(t.a)).empty());
  BOOST_TEST(!fsdb::ancestors(t.db, t.ref(t.b)).empty());

  // They can stop part way up.
  auto const range = fsdb::ancestors(t.db, t.ref(t.y));
  auto const found = std::ranges::find_if(range, [&](fsdb::Directory dir) {
    return dir.name(t.db) == "a";
  });
  BOOST_REQUIRE((found != range.end()));
  BOOST_TEST((*found).name(t.db) == "a");
  BOOST_TEST((std::next(found) == range.end()));

  // And be compared with other sequences.
  Names const expected{"b", "a"};
  auto [dir, name] = std::ranges::mismatch(
      range,
      expected,
      [&](fsdb::Directory d, std::string const& n) { return d.name(t.db) == n; });
  BOOST_TEST((dir == range.end()));
  BOOST_TEST((name == expected.end()));
}

BOOST_AUTO_TEST_CASE(descendant_child_and_sibling_ranges) {
  SmallTree t(SmallTree::files_only());
  auto const root = t.db.root();
  auto const to_names = [&](auto&& range) {
    Names result;
    for(fsdb::Record rec : range) {
      result.emplace_back(rec.name(t.db));
    }
    return result;
  };
  auto const per = boost::test_tools::per_element();

  BOOST_TEST(
      to_names(fsdb::descendants(t.db, t.a)) ==
          (Names{"b", "y.txt", "z.txt", "x.txt"}),
      per);
  BOOST_TEST(
      to_names(fsdb::descendants(t.db, root)) ==
          (Names{"a", "b", "y.txt", "z.txt", "x.txt", "c", "w.txt", "top.txt"}),
      per);

  BOOST_TEST(to_names(fsdb::children(t.db, t.a)) == (Names{"b", "x.txt"}), per);
  BOOST_TEST(to_names(fsdb::children(t.db, t.b)) == (Names{"y.txt", "z.txt"}), per);
  // The root's children are in path order too.
  BOOST_TEST(
      to_names(fsdb::children(t.db, root)) == (Names{"a", "c", "top.txt"}),
      per);

  BOOST_TEST(to_names(fsdb::siblings(t.db, t.ref(t.x))) == (Names{"b"}), per);
  BOOST_TEST(to_names(fsdb::siblings(t.db, t.ref(t.b))) == (Names{"x.txt"}), per);
  BOOST_TEST(to_names(fsdb::siblings(t.db, t.ref(t.top))) == (Names{"a", "c"}), per);
  BOOST_TEST(
      to_names(fsdb::siblings(t.db, t.ref(t.a))) == (Names{"c", "top.txt"}),
      per);
  BOOST_TEST(fsdb::siblings(t.db, t.ref(t.w)).empty());

  std::vector<fsdb::Record> found_children;
  for(fsdb::Record rec : fsdb::children(t.db, t.a)) {
    found_children.push_back(rec);
  }
  BOOST_TEST((found_children == std::vector<fsdb::Record>{t.b, t.x}));

  std::vector<fsdb::Record> found_siblings;
  for(fsdb::Record rec : fsdb::siblings(t.db, t.ref(t.y))) {
    found_siblings.push_back(rec);
  }
  BOOST_TEST((found_siblings == std::vector<fsdb::Record>{t.z}));

  // They can stop part way. The range types can be named.
  fsdb::ChildRange const range = fsdb::children(t.db, root);
  auto found = std::ranges::find_if(range, [&](fsdb::Record rec) {
    return rec.name(t.db) == "c";
  });
  BOOST_REQUIRE((found != range.end()));
  BOOST_TEST((*std::next(found)).name(t.db) == "top.txt");
}

BOOST_AUTO_TEST_CASE(is_ancestor_of_records) {
  SmallTree const t(SmallTree::files_only());
  auto const root = t.db.root();
  BOOST_TEST(fsdb::is_ancestor_of(t.db, t.a, t.ref(t.y)));
  BOOST_TEST(fsdb::is_ancestor_of(t.db, t.b, t.ref(t.y)));
  BOOST_TEST(fsdb::is_ancestor_of(t.db, t.a, t.ref(t.b)));
  BOOST_TEST(!fsdb::is_ancestor_of(t.db, t.b, t.ref(t.x)));
  BOOST_TEST(!fsdb::is_ancestor_of(t.db, t.c, t.ref(t.y)));
  BOOST_TEST(!fsdb::is_ancestor_of(t.db, t.a, t.ref(t.a)));
  BOOST_TEST(fsdb::is_ancestor_of(t.db, root, t.ref(t.top)));
  BOOST_TEST(fsdb::is_ancestor_of(t.db, root, t.ref(t.a)));
}

BOOST_AUTO_TEST_CASE(common_ancestor_of_records) {
  SmallTree t(SmallTree::files_only());
  auto root = t.db.root();
  BOOST_TEST(fsdb::common_ancestor(t.db, t.ref(t.y), t.ref(t.z)) == t.b);
  BOOST_TEST(fsdb::common_ancestor(t.db, t.ref(t.y), t.ref(t.x)) == t.a);
  BOOST_TEST(fsdb::common_ancestor(t.db, t.ref(t.x), t.ref(t.y)) == t.a);
  // A directory contains itself.
  BOOST_TEST(fsdb::common_ancestor(t.db, t.ref(t.b), t.ref(t.y)) == t.b);
  BOOST_TEST(fsdb::common_ancestor(t.db, t.ref(t.a), t.ref(t.a)) == t.a);
  BOOST_TEST(fsdb::common_ancestor(t.db, t.ref(t.x), t.ref(t.w)) == root);
  BOOST_TEST(fsdb::common_ancestor(t.db, t.ref(t.top), t.ref(t.top)) == root);
  BOOST_TEST(fsdb::common_ancestor(t.db, t.ref(t.a), t.ref(t.c)) == root);
}

BOOST_AUTO_TEST_CASE(descendant_count_and_totals) {
  SmallTree const t(SmallTree::files_only());
  auto const root = t.db.root();
  BOOST_TEST(fsdb::descendant_count(t.db, t.a) == 4u);
  BOOST_TEST(fsdb::descendant_count(t.db, t.b) == 2u);
  BOOST_TEST(fsdb::descendant_count(t.db, t.c) == 1u);
  BOOST_TEST(fsdb::descendant_count(t.db, root) == 8u);

  auto totals = fsdb::descendant_totals(t.db, t.a);
  BOOST_TEST(totals.files == 3u);
  BOOST_TEST(totals.directories == 1u);
  BOOST_REQUIRE(totals.file_bytes.has_value());
  BOOST_TEST(*totals.file_bytes == 60u);

  auto all = fsdb::descendant_totals(t.db, root);
  BOOST_TEST(all.files == 5u);
  BOOST_TEST(all.directories == 3u);
  BOOST_TEST(*all.file_bytes == 105u);

  fsdb::DatabaseCreationInfo no_sizes;
  no_sizes.include_file_size(false).include_file_modified(true);
  SmallTree unsized(no_sizes);
  auto unsized_totals = fsdb::descendant_totals(unsized.db, unsized.a);
  BOOST_TEST(unsized_totals.files == 3u);
  BOOST_TEST(!unsized_totals.file_bytes.has_value());
}

BOOST_AUTO_TEST_CASE(largest_ranks_by_attribute) {
  SmallTree const t(SmallTree::files_only());
  auto const root = t.db.root();
  using fsdb::RecordAttribute;
  BOOST_TEST(
      names(t.db, fsdb::largest(t.db, root, 2, RecordAttribute::Size)) ==
          (Names{"top.txt", "y.txt"}),
      boost::test_tools::per_element());
  BOOST_TEST(
      names(t.db, fsdb::largest(t.db, t.a, 10, RecordAttribute::Size)) ==
          (Names{"y.txt", "z.txt", "x.txt"}),
      boost::test_tools::per_element());
  BOOST_TEST(
      names(t.db, fsdb::largest(t.db, root, 3, RecordAttribute::ModifiedDate)) ==
          (Names{"z.txt", "w.txt", "x.txt"}),
      boost::test_tools::per_element());
  BOOST_TEST(fsdb::largest(t.db, t.a, 0, RecordAttribute::Size).empty());

  BOOST_CHECK_THROW(
      fsdb::largest(t.db, root, 1, RecordAttribute::Name),
      std::invalid_argument);
  BOOST_CHECK_THROW(
      fsdb::largest(t.db, root, 1, RecordAttribute::Path),
      std::invalid_argument);
  // The database has no created dates.
  BOOST_CHECK_THROW(
      fsdb::largest(t.db, root, 1, RecordAttribute::CreatedDate),
      std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(largest_includes_directories_with_the_attribute) {
  fsdb::DatabaseCreationInfo info = SmallTree::files_only();
  info.include_directory_size(true);
  SmallTree t(info);
  BOOST_TEST(
      names(t.db, fsdb::largest(t.db, t.db.root(), 3, fsdb::RecordAttribute::Size)) ==
          (Names{"a", "b", "top.txt"}),
      boost::test_tools::per_element());
}

BOOST_AUTO_TEST_CASE(visit_gives_the_typed_record) {
  SmallTree const t(SmallTree::files_only());
  auto const is_file = [](auto h) {
    return std::is_same_v<decltype(h), fsdb::File>;
  };
  BOOST_TEST(fsdb::visit(t.ref(t.x), is_file));
  BOOST_TEST(!fsdb::visit(t.ref(t.b), is_file));
  BOOST_TEST(fsdb::visit(t.ref(t.x), [](auto h) {
               return fsdb::Record(h);
             }) == t.ref(t.x));
  BOOST_TEST(fsdb::visit(t.ref(t.b), [](auto h) {
               return fsdb::Record(h);
             }) == t.ref(t.b));
}

// On a random tree, the descendants found through the path ordinal must be
// exactly the records whose ancestors include the directory.
BOOST_AUTO_TEST_CASE(descendants_match_ancestry_on_a_random_tree) {
  fsdb::Database db;
  std::mt19937 rng(3);
  std::vector<fsdb::Directory> directories{db.root()};
  {
    auto adder = db.begin_bulk_add();
    for(int i = 0; i < 3000; ++i) {
      auto const parent = directories[std::uniform_int_distribution<std::size_t>(
          0,
          directories.size() - 1)(rng)];
      // Indices make names unique among siblings.
      auto const name = std::to_string(i);
      if(i % 5 == 0) {
        directories.push_back(
            adder.add_directory_unordered(parent, fsdb::RecordProperties(name)));
      }
      else {
        adder.add_file_unordered(parent, fsdb::RecordProperties(name));
      }
    }
  }

  for(std::size_t i = 0; i < directories.size(); i += 7) {
    auto const dir = directories[i];
    std::set<fsdb::Record> found;
    fsdb::for_each_descendant(db, dir, [&](fsdb::Record rec) {
      found.insert(rec);
    });
    std::set<fsdb::Record> expected;
    for(fsdb::Record rec : db.records()) {
      if(fsdb::is_ancestor_of(db, dir, rec)) {
        expected.insert(rec);
      }
    }
    BOOST_TEST_INFO("directory " << dir);
    BOOST_TEST(found == expected);
    BOOST_TEST(fsdb::descendant_count(db, dir) == expected.size());

    // The ranges walk the same records, in the same order, as the callbacks.
    std::vector<fsdb::Record> callback;
    fsdb::for_each_descendant(db, dir, [&](fsdb::Record rec) {
      callback.push_back(rec);
    });
    std::vector<fsdb::Record> ranged;
    for(fsdb::Record rec : fsdb::descendants(db, dir)) {
      ranged.push_back(rec);
    }
    BOOST_TEST((ranged == callback));

    std::vector<fsdb::Record> children_expected;
    for(auto rec : callback) {
      if(rec.parent(db) == dir) {
        children_expected.push_back(rec);
      }
    }
    std::vector<fsdb::Record> children_found;
    for(fsdb::Record rec : fsdb::children(db, dir)) {
      children_found.push_back(rec);
    }
    BOOST_TEST((children_found == children_expected));
  }
}

BOOST_AUTO_TEST_SUITE_END()
