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
#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <iterator>
#include <memory>
#include <numeric>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "fsdb/GoodrichTree.hpp"

namespace {

template <typename Tree>
void check_contents(Tree const& tree, std::vector<int> const& reference) {
  BOOST_REQUIRE_EQUAL(tree.size(), reference.size());
  BOOST_TEST(tree.empty() == reference.empty());
  BOOST_TEST(tree.is_consistent());
  BOOST_TEST(tree.capacity() >= tree.size());
  BOOST_REQUIRE_EQUAL(
      std::distance(tree.begin(), tree.end()),
      static_cast<std::ptrdiff_t>(reference.size()));

  auto it = tree.begin();
  for(std::size_t i = 0; i < reference.size(); ++i, ++it) {
    if(*it != reference[i] || tree[i] != reference[i]) {
      BOOST_ERROR(
          "Mismatch at index " << i << ": " << *it << " != " << reference[i]);
      return;
    }
  }
  auto rit = tree.end();
  for(std::size_t i = reference.size(); i-- > 0;) {
    --rit;
    if(*rit != reference[i]) {
      BOOST_ERROR("Backward mismatch at index " << i);
      return;
    }
  }
}

template <typename Tree>
Tree make_tree(int count) {
  Tree tree;
  for(int i = 0; i < count; ++i) {
    tree.push_back(i);
  }
  return tree;
}

std::vector<int> make_reference(int count) {
  std::vector<int> reference(count);
  std::iota(reference.begin(), reference.end(), 0);
  return reference;
}

template <unsigned Levels, unsigned Skew = 0>
void test_push_back_and_pop_back() {
  using Tree = fsdb::GoodrichTree<int, Levels, Skew>;
  Tree tree;
  BOOST_TEST(tree.empty());
  std::vector<int> reference;
  // Grows through several fan outs.
  for(int i = 0; i < 5000; ++i) {
    tree.push_back(i);
    reference.push_back(i);
    if(i % 97 == 0) {
      check_contents(tree, reference);
    }
  }
  check_contents(tree, reference);
  BOOST_TEST(tree.fan_out() > 4);
  while(reference.size() > 3) {
    tree.pop_back();
    reference.pop_back();
    if(reference.size() % 89 == 0) {
      check_contents(tree, reference);
    }
  }
  check_contents(tree, reference);
  // Shrinks back as it empties.
  BOOST_TEST(tree.fan_out() == 4);
  while(!reference.empty()) {
    tree.pop_back();
    reference.pop_back();
  }
  check_contents(tree, reference);
  BOOST_TEST(tree.capacity() == 0);
  BOOST_TEST(tree.leaf_count() == 0);
}

template <unsigned Levels, unsigned Skew = 0>
void test_insert_everywhere() {
  using Tree = fsdb::GoodrichTree<int, Levels, Skew>;
  // Every size around the capacities of the first few fan outs, with the
  // insertion at every position.
  for(int size : {0, 1, 2, 3, 4, 15, 16, 17, 63, 64, 65, 100}) {
    for(int position = 0; position <= size; ++position) {
      auto tree = make_tree<Tree>(size);
      auto reference = make_reference(size);
      tree.insert(tree.begin() + position, -1);
      reference.insert(reference.begin() + position, -1);
      check_contents(tree, reference);
    }
  }
}

template <unsigned Levels, unsigned Skew = 0>
void test_erase_everywhere() {
  using Tree = fsdb::GoodrichTree<int, Levels, Skew>;
  for(int size : {1, 2, 3, 4, 15, 16, 17, 63, 64, 65, 100}) {
    for(int position = 0; position < size; ++position) {
      auto tree = make_tree<Tree>(size);
      auto reference = make_reference(size);
      auto result = tree.erase(tree.begin() + position);
      reference.erase(reference.begin() + position);
      BOOST_TEST((result - tree.begin()) == position);
      check_contents(tree, reference);
    }
  }
}

// Inserts and erases at the front, and at positions that wrap the offsets
// of the nodes, repeatedly, on a full and a part full tree.
template <unsigned Levels, unsigned Skew = 0>
void test_rotation() {
  using Tree = fsdb::GoodrichTree<int, Levels, Skew>;
  for(int size : {15, 16, 40, 64, 200}) {
    auto tree = make_tree<Tree>(size);
    auto reference = make_reference(size);
    for(int i = 0; i < 300; ++i) {
      tree.insert(tree.begin(), 1000 + i);
      reference.insert(reference.begin(), 1000 + i);
      if(i % 3 == 0) {
        tree.erase(tree.end() - 1);
        reference.erase(reference.end() - 1);
      }
      if(i % 7 == 0) {
        tree.erase(tree.begin() + size / 2);
        reference.erase(reference.begin() + size / 2);
      }
      if(i % 11 == 0) {
        check_contents(tree, reference);
      }
    }
    check_contents(tree, reference);
  }
}

template <unsigned Levels, unsigned Skew = 0>
void test_randomized(unsigned seed) {
  using Tree = fsdb::GoodrichTree<int, Levels, Skew>;
  std::mt19937 rng(seed);
  Tree tree;
  std::vector<int> reference;
  int next_value = 0;
  // The target size moves between small and large so that the tree grows
  // and shrinks through several fan outs.
  std::size_t target = 0;
  for(int step = 0; step < 40000; ++step) {
    if(step % 5000 == 0) {
      target = (step / 5000) % 2 == 0 ? 3000 : 20;
    }
    auto const grow = reference.size() < target;
    auto const choice = rng() % 100;
    auto position = reference.empty() ? 0 : rng() % (reference.size() + 1);
    if(choice < 55) {
      if(grow) {
        tree.insert(tree.begin() + position, next_value);
        reference.insert(reference.begin() + position, next_value);
        ++next_value;
      }
      else if(!reference.empty()) {
        position = rng() % reference.size();
        tree.erase(tree.begin() + position);
        reference.erase(reference.begin() + position);
      }
    }
    else if(choice < 70) {
      tree.push_back(next_value);
      reference.push_back(next_value);
      ++next_value;
    }
    else if(choice < 80 && !reference.empty()) {
      tree.pop_back();
      reference.pop_back();
    }
    else if(choice < 90) {
      std::vector<int> values(rng() % 200);
      for(auto& value : values) {
        value = next_value++;
      }
      tree.insert(tree.begin() + position, values.begin(), values.end());
      reference.insert(reference.begin() + position, values.begin(), values.end());
    }
    else if(!reference.empty()) {
      auto first = rng() % reference.size();
      auto count = std::min<std::size_t>(rng() % 150, reference.size() - first);
      tree.erase(tree.begin() + first, tree.begin() + first + count);
      reference.erase(reference.begin() + first, reference.begin() + first + count);
    }
    if(step % 500 == 0) {
      check_contents(tree, reference);
    }
  }
  check_contents(tree, reference);
}

template <unsigned Levels, unsigned Skew = 0>
void test_ranges_and_copies() {
  using Tree = fsdb::GoodrichTree<int, Levels, Skew>;
  auto tree = make_tree<Tree>(1000);
  auto reference = make_reference(1000);

  // Copy, move and swap.
  Tree copy(tree);
  check_contents(copy, reference);
  Tree assigned;
  assigned = tree;
  check_contents(assigned, reference);
  Tree moved(std::move(copy));
  check_contents(moved, reference);
  BOOST_TEST(copy.empty());
  BOOST_TEST(copy.is_consistent());
  Tree other = make_tree<Tree>(5);
  other.swap(moved);
  check_contents(other, reference);
  check_contents(moved, make_reference(5));
  moved = std::move(other);
  check_contents(moved, reference);

  // Erased elements don't leave the tree holding on to memory.
  tree.erase(tree.begin() + 10, tree.end());
  reference.resize(10);
  check_contents(tree, reference);
  BOOST_TEST(tree.capacity() < 100);
  tree.shrink_to_fit();
  check_contents(tree, reference);

  tree.assign(300, 7);
  check_contents(tree, std::vector<int>(300, 7));
  tree.assign({1, 2, 3});
  check_contents(tree, {1, 2, 3});
  tree.insert(tree.end(), 200, 9);
  BOOST_TEST(tree.size() == 203);
  BOOST_TEST(tree.back() == 9);
  tree.clear();
  check_contents(tree, {});
  Tree from_list{4, 5, 6};
  check_contents(from_list, {4, 5, 6});
  Tree from_value(70, 3);
  check_contents(from_value, std::vector<int>(70, 3));

  // An input iterator has to be read before the elements are inserted.
  std::istringstream input("10 20 30");
  auto tree2 = make_tree<Tree>(4);
  tree2.insert(
      tree2.begin() + 2,
      std::istream_iterator<int>(input),
      std::istream_iterator<int>());
  check_contents(tree2, {0, 1, 10, 20, 30, 2, 3});
}

template <unsigned Levels, unsigned Skew = 0>
void test_iterators() {
  using Tree = fsdb::GoodrichTree<int, Levels, Skew>;
  auto tree = make_tree<Tree>(300);
  auto const& const_tree = tree;
  BOOST_TEST((tree.end() - tree.begin()) == 300);
  BOOST_TEST(*(tree.begin() + 150) == 150);
  BOOST_TEST(tree.begin()[299] == 299);
  BOOST_TEST((tree.begin() < tree.end()));
  BOOST_TEST((tree.end() > tree.begin()));
  BOOST_TEST((tree.begin() <= tree.begin()));
  typename Tree::const_iterator converted = tree.begin();
  BOOST_TEST((converted == const_tree.begin()));
  BOOST_TEST(*std::prev(tree.end()) == 299);
  BOOST_TEST(*tree.rbegin() == 299);
  BOOST_TEST(const_tree.front() == 0);
  BOOST_TEST(const_tree.back() == 299);
  BOOST_TEST(const_tree.at(7) == 7);
  BOOST_CHECK_THROW(const_tree.at(300), std::out_of_range);

  // Standard algorithms.
  std::reverse(tree.begin(), tree.end());
  BOOST_TEST(tree[0] == 299);
  std::sort(tree.begin(), tree.end());
  BOOST_TEST(std::is_sorted(tree.begin(), tree.end()));
  BOOST_TEST(*std::lower_bound(tree.begin(), tree.end(), 100) == 100);
  BOOST_TEST(*std::upper_bound(tree.begin(), tree.end(), 100) == 101);
  std::rotate(tree.begin(), tree.begin() + 100, tree.end());
  BOOST_TEST(tree[0] == 100);
  BOOST_TEST(tree[199] == 299);
  BOOST_TEST(tree[200] == 0);
  BOOST_TEST(tree.is_consistent());
}

// Builds a sorted tree with duplicates by inserting at the sorted position,
// which gives nodes a range of offsets, then compares the searches over
// subranges with those of a vector.
template <unsigned Levels, unsigned Skew = 0>
void test_searches(unsigned seed, int count) {
  using Tree = fsdb::GoodrichTree<int, Levels, Skew>;
  std::mt19937 rng(seed);
  Tree tree;
  std::vector<int> reference;
  for(int i = 0; i < count; ++i) {
    int const value = static_cast<int>(rng() % (count / 3 + 1));
    auto const position = std::upper_bound(reference.begin(), reference.end(), value);
    tree.insert(tree.begin() + (position - reference.begin()), value);
    reference.insert(position, value);
    if(i % 7 == 0 && !reference.empty()) {
      // Erase and put back so the shifts go both ways.
      auto const index = rng() % reference.size();
      int const erased = reference[index];
      tree.erase(tree.begin() + index);
      reference.erase(reference.begin() + index);
      auto const back = std::upper_bound(reference.begin(), reference.end(), erased);
      tree.insert(tree.begin() + (back - reference.begin()), erased);
      reference.insert(back, erased);
    }
  }
  check_contents(tree, reference);

  auto const& const_tree = tree;
  std::less<int> less;
  for(int trial = 0; trial < 3000; ++trial) {
    auto first = rng() % (reference.size() + 1);
    auto last = first + rng() % (reference.size() - first + 1);
    int const value = static_cast<int>(rng() % (count / 3 + 3)) - 1;
    auto const expected_lower = std::lower_bound(
                                    reference.begin() + first,
                                    reference.begin() + last,
                                    value) -
                                reference.begin();
    auto const expected_upper = std::upper_bound(
                                    reference.begin() + first,
                                    reference.begin() + last,
                                    value) -
                                reference.begin();
    auto lower =
        tree.lower_bound(tree.begin() + first, tree.begin() + last, value, less);
    auto upper =
        tree.upper_bound(tree.begin() + first, tree.begin() + last, value, less);
    auto const_lower = const_tree.lower_bound(
        const_tree.begin() + first,
        const_tree.begin() + last,
        value,
        less);
    auto const_upper = const_tree.upper_bound(
        const_tree.begin() + first,
        const_tree.begin() + last,
        value,
        less);
    if((lower - tree.begin()) != expected_lower ||
       (upper - tree.begin()) != expected_upper ||
       (const_lower - const_tree.begin()) != expected_lower ||
       (const_upper - const_tree.begin()) != expected_upper) {
      BOOST_ERROR(
          "Search of [" << first << ", " << last << ") for " << value
                        << " found " << (lower - tree.begin()) << " and "
                        << (upper - tree.begin()) << ", expected "
                        << expected_lower << " and " << expected_upper);
      return;
    }
  }
}

// Rotates ranges of all sizes against std::rotate, including ones that
// start and end in different leaves and wrap past the end of a leaf.
template <unsigned Levels, unsigned Skew = 0>
void test_rotate_ranges(unsigned seed) {
  using Tree = fsdb::GoodrichTree<int, Levels, Skew>;
  std::mt19937 rng(seed);
  // Give the tree offsets by inserting and erasing at the front.
  auto tree = make_tree<Tree>(3000);
  auto reference = make_reference(3000);
  for(int i = 0; i < 200; ++i) {
    tree.insert(tree.begin() + 5, -i);
    reference.insert(reference.begin() + 5, -i);
    tree.erase(tree.begin() + 1500);
    reference.erase(reference.begin() + 1500);
  }
  for(int trial = 0; trial < 400; ++trial) {
    auto a = rng() % (reference.size() + 1);
    auto b = rng() % (reference.size() + 1);
    auto c = rng() % (reference.size() + 1);
    std::size_t v[3] = {a, b, c};
    std::sort(v, v + 3);
    auto result = tree.rotate(
        tree.begin() + v[0],
        tree.begin() + v[1],
        tree.begin() + v[2]);
    auto expected = std::rotate(
        reference.begin() + v[0],
        reference.begin() + v[1],
        reference.begin() + v[2]);
    BOOST_TEST((result - tree.begin()) == (expected - reference.begin()));
    if(trial % 20 == 0) {
      check_contents(tree, reference);
    }
  }
  check_contents(tree, reference);
}

// Elements that own something are released when they are erased, rather
// than when the slot is next used, and the tree works with elements that
// can only be moved.
template <unsigned Levels, unsigned Skew = 0>
void test_ownership() {
  auto token = std::make_shared<int>(0);
  {
    fsdb::GoodrichTree<std::shared_ptr<int>, Levels, Skew> tree;
    for(int i = 0; i < 500; ++i) {
      tree.push_back(token);
    }
    BOOST_TEST(token.use_count() == 501);
    tree.erase(tree.begin() + 100, tree.begin() + 200);
    BOOST_TEST(token.use_count() == 401);
    tree.erase(tree.begin());
    tree.pop_back();
    BOOST_TEST(token.use_count() == 399);
    tree.insert(tree.begin() + 5, token);
    BOOST_TEST(token.use_count() == 400);
    tree.clear();
    BOOST_TEST(token.use_count() == 1);
    for(int i = 0; i < 100; ++i) {
      tree.push_back(token);
    }
  }
  BOOST_TEST(token.use_count() == 1);

  fsdb::GoodrichTree<std::unique_ptr<int>, Levels, Skew> pointers;
  for(int i = 0; i < 200; ++i) {
    pointers.insert(pointers.begin(), std::make_unique<int>(i));
  }
  pointers.erase(pointers.begin() + 50);
  BOOST_TEST(pointers.size() == 199);
  BOOST_TEST(*pointers[0] == 199);

  fsdb::GoodrichTree<std::string, Levels, Skew> strings;
  for(int i = 0; i < 300; ++i) {
    strings.insert(strings.begin() + i / 2, std::string(40, 'a' + i % 26));
  }
  strings.erase(strings.begin() + 20, strings.begin() + 250);
  BOOST_TEST(strings.size() == 70);
  BOOST_TEST(strings.is_consistent());
}

} // namespace

#define FSDB_GOODRICH_TESTS(Levels, Skew)                                      \
  BOOST_AUTO_TEST_SUITE(GoodrichTree_##Levels##_##Skew)                        \
  BOOST_AUTO_TEST_CASE(PushBackAndPopBack) {                                   \
    test_push_back_and_pop_back<Levels, Skew>();                               \
  }                                                                            \
  BOOST_AUTO_TEST_CASE(InsertEverywhere) {                                     \
    test_insert_everywhere<Levels, Skew>();                                    \
  }                                                                            \
  BOOST_AUTO_TEST_CASE(EraseEverywhere) {                                      \
    test_erase_everywhere<Levels, Skew>();                                     \
  }                                                                            \
  BOOST_AUTO_TEST_CASE(Rotation) {                                             \
    test_rotation<Levels, Skew>();                                             \
  }                                                                            \
  BOOST_AUTO_TEST_CASE(Randomized) {                                           \
    test_randomized<Levels, Skew>(1);                                          \
    test_randomized<Levels, Skew>(2);                                          \
  }                                                                            \
  BOOST_AUTO_TEST_CASE(RangesAndCopies) {                                      \
    test_ranges_and_copies<Levels, Skew>();                                    \
  }                                                                            \
  BOOST_AUTO_TEST_CASE(Iterators) {                                            \
    test_iterators<Levels, Skew>();                                            \
  }                                                                            \
  BOOST_AUTO_TEST_CASE(Ownership) {                                            \
    test_ownership<Levels, Skew>();                                            \
  }                                                                            \
  BOOST_AUTO_TEST_CASE(RotateRanges) {                                         \
    test_rotate_ranges<Levels, Skew>(1);                                       \
    test_rotate_ranges<Levels, Skew>(2);                                       \
  }                                                                            \
  BOOST_AUTO_TEST_CASE(Searches) {                                             \
    test_searches<Levels, Skew>(1, 20);                                        \
    test_searches<Levels, Skew>(2, 300);                                       \
    test_searches<Levels, Skew>(3, 5000);                                      \
  }                                                                            \
  BOOST_AUTO_TEST_SUITE_END()

FSDB_GOODRICH_TESTS(2, 0)
FSDB_GOODRICH_TESTS(3, 0)
FSDB_GOODRICH_TESTS(4, 0)
FSDB_GOODRICH_TESTS(2, 2)
FSDB_GOODRICH_TESTS(3, 1)
