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
#ifndef FSDB_GOODRICHTREE_HPP
#define FSDB_GOODRICHTREE_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep
#include "fsdb/Prefetch.hpp"

#include <algorithm>
#include <boost/stl_interfaces/iterator_interface.hpp>
#include <boost/stl_interfaces/sequence_container_interface.hpp>
#include <concepts>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace fsdb {

// A sequence stored as a tiered vector, from Goodrich and Kloss, "Tiered
// Vectors: Efficient Dynamic Arrays for Rank-Based Sequences" (WADS 1999).
//
// The elements are stored in a tree of Levels levels with a fan out of
// l = 2^k children per node, where k is chosen so that l^Levels is at least
// the size. Leaves are arrays of l elements. A node at level j holds l
// children and so covers l^j element slots. Only the leaves that hold
// elements are allocated.
//
// Every node is a circular array: it has an offset, and the element with
// index i in the node is in slot (i + offset) mod l^j. Slot s of a node at
// level j is in its child s / l^(j-1), at index s mod l^(j-1) in that child.
// Finding an element is Levels steps down the tree, each costing a mask and a
// shift.
//
// Inserting at index i has to move each element from i to the end up by one.
// The children from the one holding i to the one holding the end are
// processed in turn. The first and last children shift part of their
// elements. Every child between them is shifted as a whole, which is done by
// decrementing its offset, then exchanging the element in the slot that is
// now at the front, which was the last, with the one carried in from the
// child before. That costs Levels steps for each child. Erasing is the same
// in reverse. So insert and erase cost O(Levels * l), where l is about
// size^(1/Levels), rather than O(size).
//
// Memory is allocated a leaf at a time, when its first slot is needed, and a
// leaf is freed when it no longer holds any elements. Only a few leaves are
// partly full, so the container fits in about size + Levels * l elements,
// plus the nodes above the leaves, which hold one pointer per l^(Levels-1)
// elements. When the tree is full the fan out is doubled and the tree
// rebuilt, and it is halved and rebuilt if erasing leaves it less than half
// full, so rebuilding costs O(Levels) for each insert or erase.
//
// T must be default constructible: leaves are filled with default
// constructed elements when they are allocated, so that moving elements
// between slots is always an assignment. Erased elements are replaced by
// default constructed ones to release what they own.
template <typename T, unsigned Levels = 2, unsigned LeafSkew = 0>
class GoodrichTree
    : public boost::stl_interfaces::sequence_container_interface<
          GoodrichTree<T, Levels, LeafSkew>,
          boost::stl_interfaces::element_layout::discontiguous> {
  static_assert(Levels >= 2, "A tiered vector needs at least two levels");
  static_assert(std::default_initializable<T> && std::movable<T>);

 private:
  using base_type = boost::stl_interfaces::sequence_container_interface<
      GoodrichTree<T, Levels, LeafSkew>,
      boost::stl_interfaces::element_layout::discontiguous>;

  // A node of the tree, as its parent holds it. The links to the children of
  // a node are in one array so that visiting the children in turn reads
  // memory in order.
  struct Link {
    // A leaf's array of elements, or an inner node's array of links to its
    // children. Null until something is stored in it.
    void* ptr = nullptr;
    // The slot that holds index 0.
    std::size_t offset = 0;
    // Leaves only: the number of slots that hold elements.
    std::size_t live = 0;
  };

  // Random access is Levels steps down the tree, so iterators remember the
  // run of elements around their position that are next to each other in
  // memory and in the sequence, and only go down the tree again when they
  // leave it. Like those of a vector, they are invalidated by changing the
  // container.
  template <bool IsConst>
  class iterator_impl
      : public boost::stl_interfaces::iterator_interface<
            iterator_impl<IsConst>,
            std::random_access_iterator_tag,
            T,
            std::conditional_t<IsConst, T const&, T&>,
            std::conditional_t<IsConst, T const*, T*>> {
   private:
    using owner_ptr = std::conditional_t<IsConst, GoodrichTree const*, GoodrichTree*>;
    friend class iterator_impl<!IsConst>;

   public:
    using difference_type = std::ptrdiff_t;

    iterator_impl() = default;
    iterator_impl(difference_type index, owner_ptr owner)
        : index_(index)
        , owner_(owner) {
      refill();
    }

    template <bool OtherConst, std::enable_if_t<IsConst && !OtherConst, int> = 0>
    iterator_impl(iterator_impl<OtherConst> const& other)
        : index_(other.index_)
        , owner_(other.owner_)
        , ptr_(other.ptr_)
        , begin_(other.begin_)
        , end_(other.end_) {
    }

    std::conditional_t<IsConst, T const&, T&> operator*() const {
      return *ptr_;
    }

    iterator_impl& operator++() {
      ++index_;
      if(++ptr_ == end_) {
        refill();
      }
      return *this;
    }

    // Postfix increment and decrement are defined here rather than taken
    // from iterator_interface with a using-declaration, which would also
    // bring in its prefix versions. Those are constrained, so overload
    // resolution would prefer them to these, and they go through +=.
    iterator_impl operator++(int) {
      auto result = *this;
      ++*this;
      return result;
    }

    iterator_impl& operator--() {
      --index_;
      if(ptr_ == begin_) {
        refill();
      }
      else {
        --ptr_;
      }
      return *this;
    }

    iterator_impl operator--(int) {
      auto result = *this;
      --*this;
      return result;
    }

    iterator_impl& operator+=(difference_type n) {
      index_ += n;
      if(n >= 0 ? n < end_ - ptr_ : -n <= ptr_ - begin_) {
        ptr_ += n;
      }
      else {
        refill();
      }
      return *this;
    }

    // A friend rather than a member so that it doesn't hide the operator-
    // for subtracting a distance that iterator_interface provides, which is
    // a member in some configurations of stl_interfaces.
    friend difference_type operator-(iterator_impl const& a, iterator_impl const& b) {
      return a.index_ - b.index_;
    }

    bool operator==(iterator_impl const& other) const {
      return index_ == other.index_;
    }

    bool operator<(iterator_impl const& other) const {
      return index_ < other.index_;
    }

    bool operator<=(iterator_impl const& other) const {
      return index_ <= other.index_;
    }

    bool operator>(iterator_impl const& other) const {
      return index_ > other.index_;
    }

    bool operator>=(iterator_impl const& other) const {
      return index_ >= other.index_;
    }

   private:
    friend class GoodrichTree;

    void refill() {
      owner_->locate_run(static_cast<std::size_t>(index_), ptr_, begin_, end_);
    }

    difference_type index_ = 0;
    owner_ptr owner_ = nullptr;
    // The element at index_, and the elements from begin_ to end_ that are
    // next to it in memory and in the sequence. All null at the end.
    T* ptr_ = nullptr;
    T* begin_ = nullptr;
    T* end_ = nullptr;
  };

 public:
  using value_type = T;
  using pointer = T*;
  using const_pointer = T const*;
  using reference = value_type&;
  using const_reference = value_type const&;
  using size_type = std::size_t;
  using difference_type = std::ptrdiff_t;
  using iterator = iterator_impl<false>;
  using const_iterator = iterator_impl<true>;
  using reverse_iterator = boost::stl_interfaces::reverse_iterator<iterator>;
  using const_reverse_iterator = boost::stl_interfaces::reverse_iterator<const_iterator>;

  BOOST_STL_INTERFACES_STATIC_ASSERT_CONCEPT(iterator, std::random_access_iterator);
  BOOST_STL_INTERFACES_STATIC_ASSERT_CONCEPT(const_iterator, std::random_access_iterator);

  BOOST_STL_INTERFACES_STATIC_ASSERT_ITERATOR_TRAITS(
      iterator,
      std::random_access_iterator_tag,
      std::random_access_iterator,
      T,
      T&,
      T*,
      std::ptrdiff_t);
  BOOST_STL_INTERFACES_STATIC_ASSERT_ITERATOR_TRAITS(
      const_iterator,
      std::random_access_iterator_tag,
      std::random_access_iterator,
      T,
      T const&,
      T const*,
      std::ptrdiff_t);

  GoodrichTree() = default;

  GoodrichTree(size_type n, T const& value) {
    assign(n, value);
  }

  template <std::input_iterator InputIterator>
  GoodrichTree(InputIterator first, InputIterator last) {
    append(first, last);
  }

  GoodrichTree(std::initializer_list<T> list)
      : GoodrichTree(list.begin(), list.end()) {
  }

  GoodrichTree(GoodrichTree const& other) {
    append(other.begin(), other.end());
  }

  GoodrichTree& operator=(GoodrichTree const& other) {
    if(this != &other) {
      assign(other.begin(), other.end());
    }
    return *this;
  }

  // Moving leaves other empty.
  GoodrichTree(GoodrichTree&& other) noexcept {
    swap(other);
  }

  GoodrichTree& operator=(GoodrichTree&& other) noexcept {
    if(this != &other) {
      clear();
      swap(other);
    }
    return *this;
  }

  GoodrichTree& operator=(std::initializer_list<T> list) {
    assign(list);
    return *this;
  }

  ~GoodrichTree() {
    destroy(root_, Levels);
  }

  // Frees all of the memory.
  void clear() {
    destroy(root_, Levels);
    root_ = Link();
    size_ = 0;
    leaves_ = 0;
    log_fan_out_ = kInitialLogFanOut;
  }

  // Rebuilds the tree with the smallest fan out that holds the elements,
  // which also frees any leaves that are mostly unused.
  void shrink_to_fit() {
    if(size_ == 0) {
      clear();
      return;
    }
    rebuild(log_fan_out_for(size_));
  }

  // sequence_container_interface provides these, but implements assigning
  // a range by assigning over the existing elements one at a time.
  template <std::input_iterator InputIterator>
  void assign(InputIterator first, InputIterator last) {
    clear();
    append(first, last);
  }

  void assign(size_type n, T const& value) {
    clear();
    reserve_slots(n);
    for(size_type i = 0; i < n; ++i) {
      push_back_value(T(value));
    }
  }

  void assign(std::initializer_list<T> list) {
    clear();
    append(list.begin(), list.end());
  }

  void swap(GoodrichTree& other) noexcept {
    std::swap(root_, other.root_);
    std::swap(size_, other.size_);
    std::swap(leaves_, other.leaves_);
    std::swap(leaf_serial_, other.leaf_serial_);
    std::swap(log_fan_out_, other.log_fan_out_);
  }

  // sequence_container_interface provides the rest of the container
  // interface in terms of these members. It would also provide the const
  // begin() and end() from the non-const ones, but these hide them.
  iterator begin() {
    return iterator(0, this);
  }

  iterator end() {
    return iterator(static_cast<difference_type>(size_), this);
  }

  const_iterator begin() const {
    return const_iterator(0, this);
  }

  const_iterator end() const {
    return const_iterator(static_cast<difference_type>(size_), this);
  }

  // Cheaper than the versions in terms of begin().
  reference operator[](size_type index) {
    BOOST_ASSERT(index < size_);
    return locate(index);
  }

  const_reference operator[](size_type index) const {
    BOOST_ASSERT(index < size_);
    return locate(index);
  }

  // The element is constructed before making room for it, which can move
  // the elements that args refer to. emplace does the same.
  template <typename... Args>
  reference emplace_back(Args&&... args) {
    return push_back_value(T(std::forward<Args>(args)...));
  }

  // Cheaper than the version in terms of erase().
  void pop_back() {
    BOOST_ASSERT(!empty());
    erase_index(size_ - 1);
  }

  // Cheaper than the versions in terms of begin() and end().
  bool empty() const {
    return size_ == 0;
  }

  std::size_t size() const {
    return size_;
  }

  // The number of elements that fit in the leaves that are allocated.
  std::size_t capacity() const {
    return leaves_ * leaf_size();
  }

  // The number of children of each node, and the number of elements in each
  // leaf. The tree can hold fan_out() ^ Levels elements before it has to be
  // rebuilt with a larger fan out.
  std::size_t fan_out() const {
    return std::size_t{1} << log_fan_out_;
  }

  std::size_t leaf_size() const {
    return std::size_t{1} << (log_fan_out_ + LeafSkew);
  }

  std::size_t leaf_count() const {
    return leaves_;
  }

  // Checks the bookkeeping, for tests and diagnostics: that the number of
  // elements held by the leaves is the size, that no leaf is allocated
  // without elements, and that the leaves that are counted are those that
  // exist.
  bool is_consistent() const {
    if(!root_.ptr) {
      return size_ == 0 && leaves_ == 0;
    }
    std::size_t leaves = 0;
    std::size_t live = 0;
    bool valid = true;
    count_leaves(root_, Levels, leaves, live, valid);
    return valid && leaves == leaves_ && live == size_ &&
           size_ <= capacity_for(log_fan_out_);
  }

  template <typename... Args>
  iterator emplace(const_iterator cpos, Args&&... args) {
    auto const index = static_cast<std::size_t>(cpos.index_);
    BOOST_ASSERT(index <= size_);
    insert_value(index, T(std::forward<Args>(args)...));
    return iterator(static_cast<difference_type>(index), this);
  }

  // Declaring insert hides the versions of it that
  // sequence_container_interface provides in terms of emplace and inserting
  // a range. Its version for an initializer_list is constrained such that
  // it's never used, so that's defined here.
  using base_type::insert;

  // Inserts [first, last), which must not be in this container. A few
  // elements are inserted one at a time. For more than that it's cheaper to
  // append them all, then rotate them into place.
  template <std::input_iterator InputIterator>
  iterator insert(const_iterator pos, InputIterator first, InputIterator last) {
    auto const index = static_cast<std::size_t>(pos.index_);
    BOOST_ASSERT(index <= size_);
    if constexpr(!std::forward_iterator<InputIterator>) {
      // The elements can only be counted by reading them.
      std::vector<T> elements(first, last);
      return insert(
          pos,
          std::make_move_iterator(elements.begin()),
          std::make_move_iterator(elements.end()));
    }
    else {
      auto const count = static_cast<std::size_t>(std::distance(first, last));
      auto const tail = size_ - index;
      if(index == size_) {
        append(first, last);
      }
      else if(count * fan_out() <= tail) {
        for(std::size_t i = 0; i < count; ++i, ++first) {
          insert_value(index + i, T(*first));
        }
      }
      else {
        auto const old_size = static_cast<difference_type>(size_);
        append(first, last);
        rotate(
            begin() + static_cast<difference_type>(index),
            begin() + old_size,
            end());
      }
      return iterator(static_cast<difference_type>(index), this);
    }
  }

  iterator insert(const_iterator pos, std::initializer_list<T> list) {
    return insert(pos, list.begin(), list.end());
  }

  // Cheaper than the version in terms of erasing a range, which also
  // doesn't return an iterator.
  iterator erase(const_iterator pos) {
    auto const index = static_cast<std::size_t>(pos.index_);
    erase_index(index);
    return iterator(static_cast<difference_type>(index), this);
  }

  // A few elements are erased one at a time. For more than that it's
  // cheaper to move the elements after the range down, then remove those
  // left over at the end.
  iterator erase(const_iterator first, const_iterator last) {
    auto const index = static_cast<std::size_t>(first.index_);
    auto const end_index = static_cast<std::size_t>(last.index_);
    BOOST_ASSERT(index <= end_index && end_index <= size_);
    auto const count = end_index - index;
    auto const tail = size_ - end_index;
    if(count * fan_out() <= tail) {
      for(std::size_t i = 0; i < count; ++i) {
        erase_index(index);
      }
    }
    else if(count > 0) {
      move_elements_down(end_index, tail, index);
      for(std::size_t i = 0; i < count; ++i) {
        pop_back();
      }
    }
    return iterator(static_cast<difference_type>(index), this);
  }

  // Rotates [first, last) so that middle becomes the first element, like
  // std::rotate, and returns the new position of the element that was
  // first. The smaller of the two parts is set aside, the larger moved over
  // by whole runs of elements at a time, and the smaller put back, so this
  // needs room for min(middle - first, last - middle) extra elements.
  iterator rotate(iterator first, iterator middle, iterator last) {
    auto const f = static_cast<std::size_t>(first.index_);
    auto const m = static_cast<std::size_t>(middle.index_);
    auto const l = static_cast<std::size_t>(last.index_);
    if(f == m) {
      return last;
    }
    if(m == l) {
      return first;
    }
    auto const left = m - f;
    auto const right = l - m;
    if(left <= right) {
      auto saved = take_elements(f, left);
      move_elements_down(m, right, f);
      put_elements(saved, l - left);
    }
    else {
      auto saved = take_elements(m, right);
      move_elements_up(f, left, f + right);
      put_elements(saved, f);
    }
    return iterator(static_cast<difference_type>(f + right), this);
  }

  // Binary searches for the first position in [first, last) at which compare
  // against value says the element isn't before it (lower_bound), or is
  // after it (upper_bound), like std::lower_bound and std::upper_bound. The
  // range must be partitioned by compare. These search the children of each
  // node, rather than finding every element they probe from the root, then
  // search within the leaf directly.
  template <typename Compare>
  iterator lower_bound(
      const_iterator first,
      const_iterator last,
      T const& value,
      Compare compare) {
    return iterator(
        partition_point_index(
            first,
            last,
            [&](T const& x) { return compare(x, value); }),
        this);
  }

  template <typename Compare>
  iterator upper_bound(
      const_iterator first,
      const_iterator last,
      T const& value,
      Compare compare) {
    return iterator(
        partition_point_index(
            first,
            last,
            [&](T const& x) { return !compare(value, x); }),
        this);
  }

  template <typename Compare>
  const_iterator lower_bound(
      const_iterator first,
      const_iterator last,
      T const& value,
      Compare compare) const {
    return const_iterator(
        partition_point_index(
            first,
            last,
            [&](T const& x) { return compare(x, value); }),
        this);
  }

  template <typename Compare>
  const_iterator upper_bound(
      const_iterator first,
      const_iterator last,
      T const& value,
      Compare compare) const {
    return const_iterator(
        partition_point_index(
            first,
            last,
            [&](T const& x) { return !compare(value, x); }),
        this);
  }

  static constexpr unsigned kLevels = Levels;

 private:
  // The tree starts with a fan out of 4, which holds 4^Levels elements.
  static constexpr unsigned kInitialLogFanOut = 2;
  // How many leaves ahead of the one being rotated to prefetch.
  static constexpr std::size_t kPrefetchAhead = 8;
  // The largest number of elements a tree can hold is 2^kMaxLogCapacity.
  static constexpr unsigned kMaxLogCapacity = 60;

  static std::size_t capacity_for(unsigned log_fan_out) {
    return std::size_t{1} << (log_fan_out * Levels + LeafSkew);
  }

  // The smallest fan out, which is at least the initial one, for a tree
  // that holds n elements.
  static unsigned log_fan_out_for(std::size_t n) {
    unsigned log_fan_out = kInitialLogFanOut;
    while(capacity_for(log_fan_out) < n) {
      ++log_fan_out;
    }
    return log_fan_out;
  }

  // The number of bits of the slot number in a node at the given level.
  // Leaves hold 2^LeafSkew times as many elements as an inner node has
  // children, because moving elements within a leaf costs much less than
  // visiting a child.
  unsigned node_bits(unsigned level) const {
    return log_fan_out_ + LeafSkew + log_fan_out_ * (level - 1);
  }

  // The mask of the slots in a node at the given level.
  std::size_t slot_mask(unsigned level) const {
    return (std::size_t{1} << node_bits(level)) - 1;
  }

  static T* elements(Link const& leaf) {
    return static_cast<T*>(leaf.ptr);
  }

  static Link* links(Link const& node) {
    return static_cast<Link*>(node.ptr);
  }

  // Returns the element at index in the node at the given level.
  T& locate_in(Link& node, unsigned level, std::size_t index) const {
    Link* current = &node;
    for(; level > 1; --level) {
      auto const slot = (index + current->offset) & slot_mask(level);
      current = &links(*current)[slot >> node_bits(level - 1)];
      BOOST_ASSERT(current->ptr);
      index = slot & slot_mask(level - 1);
    }
    return elements(*current)[(index + current->offset) & slot_mask(1)];
  }

  T& locate(std::size_t index) const {
    return locate_in(root_, Levels, index);
  }

  // Finds the element at index, and the run of elements around it that are
  // next to each other in memory and in the sequence: [begin, end) contains
  // ptr. A run ends where the index leaves a leaf, or a child at any level,
  // or the slots wrap past the end of the leaf's array. Sets them to null
  // if index is the end.
  void locate_run(std::size_t index, T*& ptr, T*& begin, T*& end) const {
    if(index >= size_) {
      ptr = begin = end = nullptr;
      return;
    }
    Link* node = &root_;
    std::size_t forward = size_ - index;
    std::size_t backward = index + 1;
    for(unsigned level = Levels; level > 1; --level) {
      auto const node_slots = slot_mask(level) + 1;
      auto const child_slots = slot_mask(level - 1) + 1;
      auto const slot = (index + node->offset) & (node_slots - 1);
      auto const in_child = slot & (child_slots - 1);
      forward = std::min({forward, node_slots - index, child_slots - in_child});
      backward = std::min({backward, index + 1, in_child + 1});
      node = &links(*node)[slot >> node_bits(level - 1)];
      index = in_child;
    }
    auto const leaf_slots = slot_mask(1) + 1;
    auto const slot = (index + node->offset) & (leaf_slots - 1);
    forward = std::min({forward, leaf_slots - index, leaf_slots - slot});
    backward = std::min({backward, index + 1, slot + 1});
    ptr = elements(*node) + slot;
    begin = ptr - (backward - 1);
    end = ptr + forward;
  }

  // Returns the element in a slot of the node at the given level. Unlike an
  // index, the slot doesn't depend on the offset of the node.
  T& slot_ref(Link& node, unsigned level, std::size_t slot) const {
    if(level == 1) {
      return elements(node)[slot];
    }
    Link& child = links(node)[slot >> node_bits(level - 1)];
    BOOST_ASSERT(child.ptr);
    return locate_in(child, level - 1, slot & slot_mask(level - 1));
  }

  // Allocates the contents of a node that has none.
  void allocate(Link& node, unsigned level) {
    BOOST_ASSERT(!node.ptr);
    if(level == 1) {
      node.ptr = new T[leaf_size()]();
      ++leaves_;
    }
    else {
      node.ptr = new Link[fan_out()]();
    }
    node.live = 0;
    node.offset = 0;
    if(level == 1) {
      // Leaves are arrays of 2^k elements, so the elements at the same
      // offset in different leaves are a multiple of 2^k bytes apart and
      // compete for the same few lines of the cache. Rotating the leaves
      // by different amounts spreads them. Inserting and erasing visit one
      // element in each leaf, so this makes them about seven times faster.
      node.offset = (leaf_serial_++ * 0x9E3779B97F4A7C15ull >> 32) & slot_mask(1);
    }
  }

  // Frees the contents of a node, and of its descendants.
  void destroy(Link& node, unsigned level) {
    if(!node.ptr) {
      return;
    }
    if(level == 1) {
      delete[] elements(node);
      --leaves_;
    }
    else {
      for(std::size_t i = 0; i < fan_out(); ++i) {
        destroy(links(node)[i], level - 1);
      }
      delete[] links(node);
    }
    node = Link();
  }

  // Returns the element at index, which is the first one past the end, and
  // counts it as holding an element, allocating what's needed.
  T& claim_slot(std::size_t index) {
    if(!root_.ptr) {
      allocate(root_, Levels);
    }
    Link* node = &root_;
    for(unsigned level = Levels; level > 1; --level) {
      auto const slot = (index + node->offset) & slot_mask(level);
      Link& child = links(*node)[slot >> node_bits(level - 1)];
      if(!child.ptr) {
        allocate(child, level - 1);
      }
      node = &child;
      index = slot & slot_mask(level - 1);
    }
    ++node->live;
    return elements(*node)[(index + node->offset) & slot_mask(1)];
  }

  // Stops counting the element at index, which is the new size, as holding
  // an element, and frees its leaf if that was the last.
  void release_slot(std::size_t index) {
    Link* node = &root_;
    for(unsigned level = Levels; level > 1; --level) {
      auto const slot = (index + node->offset) & slot_mask(level);
      node = &links(*node)[slot >> node_bits(level - 1)];
      BOOST_ASSERT(node->ptr);
      index = slot & slot_mask(level - 1);
    }
    BOOST_ASSERT(node->live > 0);
    if(--node->live == 0) {
      destroy(*node, 1);
    }
  }

  void count_leaves(
      Link const& node,
      unsigned level,
      std::size_t& leaves,
      std::size_t& live,
      bool& valid) const {
    if(level == 1) {
      ++leaves;
      live += node.live;
      valid = valid && node.live > 0 && node.live <= leaf_size();
      return;
    }
    for(std::size_t i = 0; i < fan_out(); ++i) {
      if(links(node)[i].ptr) {
        count_leaves(links(node)[i], level - 1, leaves, live, valid);
      }
    }
  }

  // Moves the elements to a tree with a different fan out, which must be
  // large enough for them. The new tree is filled from the start, so every
  // offset is 0 and index i is in slot i.
  void rebuild(unsigned log_fan_out) {
    BOOST_ASSERT(log_fan_out * Levels <= kMaxLogCapacity);
    BOOST_ASSERT(capacity_for(log_fan_out) >= size_);
    GoodrichTree next;
    next.log_fan_out_ = log_fan_out;
    for(std::size_t i = 0; i < size_; ++i) {
      next.claim_slot(i) = std::move(locate(i));
    }
    next.size_ = size_;
    swap(next);
  }

  // Makes the tree large enough to hold n elements.
  void reserve_slots(std::size_t n) {
    auto const log_fan_out = std::max(log_fan_out_, log_fan_out_for(n));
    if(log_fan_out != log_fan_out_) {
      rebuild(log_fan_out);
    }
  }

  // Called after erasing. The fan out is reduced, as it's increased when
  // the tree is full, but not until the tree is only half full at the
  // smaller fan out so that alternately inserting and erasing doesn't
  // rebuild it each time.
  void maybe_shrink() {
    if(log_fan_out_ > kInitialLogFanOut &&
       size_ <= capacity_for(log_fan_out_ - 1) / 2) {
      rebuild(log_fan_out_for(size_));
    }
  }

  reference push_back_value(T&& value) {
    if(size_ == capacity_for(log_fan_out_)) {
      rebuild(log_fan_out_ + 1);
    }
    T& slot = claim_slot(size_);
    slot = std::move(value);
    ++size_;
    return slot;
  }

  void insert_value(std::size_t index, T&& value) {
    if(index == size_) {
      push_back_value(std::move(value));
      return;
    }
    if(size_ == capacity_for(log_fan_out_)) {
      rebuild(log_fan_out_ + 1);
    }
    // The element past the end becomes part of the sequence. It is then
    // moved over by the shift, so the value that comes out is not needed.
    claim_slot(size_);
    shift_right(root_, Levels, index, size_, std::move(value));
    ++size_;
  }

  void erase_index(std::size_t index) {
    BOOST_ASSERT(index < size_);
    // The erased element is returned and destroyed here. A default
    // constructed element takes the place of the last.
    shift_left(root_, Levels, index, size_ - 1, T());
    --size_;
    release_slot(size_);
    if(size_ == 0) {
      clear();
    }
    else {
      maybe_shrink();
    }
  }

  // Appends [first, last).
  template <typename Iterator>
  void append(Iterator first, Iterator last) {
    if constexpr(std::forward_iterator<Iterator>) {
      reserve_slots(size_ + static_cast<std::size_t>(std::distance(first, last)));
    }
    for(; first != last; ++first) {
      push_back_value(T(*first));
    }
  }

  // Shifts the elements of the node at the given level with indexes in
  // [first, last] up by one, putting value at first. Returns the element
  // that was at last.
  T shift_right(Link& node, unsigned level, std::size_t first, std::size_t last, T value) const {
    auto const mask = slot_mask(level);
    if(first == 0 && last == mask) {
      // The whole node: rotate it, so that the last element's slot becomes
      // the first, then exchange the element in it.
      node.offset = (node.offset + mask) & mask;
      T& slot = slot_ref(node, level, node.offset);
      T result = std::move(slot);
      slot = std::move(value);
      return result;
    }
    auto const a = (first + node.offset) & mask;
    auto const b = (last + node.offset) & mask;
    if(level == 1) {
      return shift_leaf_right(node, a, b, std::move(value));
    }
    if(a <= b) {
      return shift_slots_right(node, level, a, b, std::move(value));
    }
    // The slots wrap past the end of the node. What leaves the last slot
    // enters the first.
    T carried = shift_slots_right(node, level, a, mask, std::move(value));
    return shift_slots_right(node, level, 0, b, std::move(carried));
  }

  // Shifts the elements of the node in slots [a, b] up by one slot.
  T shift_slots_right(Link& node, unsigned level, std::size_t a, std::size_t b, T value) const {
    auto const child_bits = node_bits(level - 1);
    auto const child_mask = (std::size_t{1} << child_bits) - 1;
    auto const first_child = a >> child_bits;
    auto const last_child = b >> child_bits;
    auto const child = [&](std::size_t i) -> Link& {
      BOOST_ASSERT(links(node)[i].ptr);
      return links(node)[i];
    };
    if(first_child == last_child) {
      return shift_right(
          child(first_child),
          level - 1,
          a & child_mask,
          b & child_mask,
          std::move(value));
    }
    T carried = shift_right(
        child(first_child),
        level - 1,
        a & child_mask,
        child_mask,
        std::move(value));
    if(level == 2) {
      // The children in between are leaves that are rotated as a whole.
      // This is the loop that costs the most when inserting, so it reads
      // the links in order and prefetches the elements a few leaves ahead.
      Link* const children = links(node);
      for(auto i = first_child + 1; i < last_child; ++i) {
        if(i + kPrefetchAhead < last_child) {
          Link const& ahead = children[i + kPrefetchAhead];
          detail::prefetch(
              elements(ahead) + ((ahead.offset + child_mask) & child_mask));
        }
        Link& leaf = children[i];
        leaf.offset = (leaf.offset + child_mask) & child_mask;
        std::swap(elements(leaf)[leaf.offset], carried);
      }
    }
    else {
      for(auto i = first_child + 1; i < last_child; ++i) {
        carried = shift_right(child(i), level - 1, 0, child_mask, std::move(carried));
      }
    }
    return shift_right(child(last_child), level - 1, 0, b & child_mask, std::move(carried));
  }

  // Shifts the elements of the leaf in slots [a, b] up by one slot, putting
  // value in slot a and returning the element that was in slot b. The slots
  // wrap if a is after b.
  T shift_leaf_right(Link& leaf, std::size_t a, std::size_t b, T value) const {
    T* const e = elements(leaf);
    auto const last_slot = slot_mask(1);
    T result = std::move(e[b]);
    if(a <= b) {
      std::move_backward(e + a, e + b, e + b + 1);
    }
    else {
      std::move_backward(e, e + b, e + b + 1);
      e[0] = std::move(e[last_slot]);
      std::move_backward(e + a, e + last_slot, e + last_slot + 1);
    }
    e[a] = std::move(value);
    return result;
  }

  // Shifts the elements of the node at the given level with indexes in
  // [first, last] down by one, putting value at last. Returns the element
  // that was at first.
  T shift_left(Link& node, unsigned level, std::size_t first, std::size_t last, T value) const {
    auto const mask = slot_mask(level);
    if(first == 0 && last == mask) {
      // The whole node: the first element's slot becomes the last.
      auto const old_offset = node.offset;
      node.offset = (old_offset + 1) & mask;
      T& slot = slot_ref(node, level, old_offset);
      T result = std::move(slot);
      slot = std::move(value);
      return result;
    }
    auto const a = (first + node.offset) & mask;
    auto const b = (last + node.offset) & mask;
    if(level == 1) {
      return shift_leaf_left(node, a, b, std::move(value));
    }
    if(a <= b) {
      return shift_slots_left(node, level, a, b, std::move(value));
    }
    // The slots wrap past the end of the node. What leaves the first slot
    // enters the last.
    T carried = shift_slots_left(node, level, 0, b, std::move(value));
    return shift_slots_left(node, level, a, mask, std::move(carried));
  }

  T shift_slots_left(Link& node, unsigned level, std::size_t a, std::size_t b, T value) const {
    auto const child_bits = node_bits(level - 1);
    auto const child_mask = (std::size_t{1} << child_bits) - 1;
    auto const first_child = a >> child_bits;
    auto const last_child = b >> child_bits;
    auto const child = [&](std::size_t i) -> Link& {
      BOOST_ASSERT(links(node)[i].ptr);
      return links(node)[i];
    };
    if(first_child == last_child) {
      return shift_left(
          child(first_child),
          level - 1,
          a & child_mask,
          b & child_mask,
          std::move(value));
    }
    T carried =
        shift_left(child(last_child), level - 1, 0, b & child_mask, std::move(value));
    if(level == 2) {
      Link* const children = links(node);
      for(auto i = last_child; i-- > first_child + 1;) {
        if(i >= first_child + 1 + kPrefetchAhead) {
          Link const& ahead = children[i - kPrefetchAhead];
          detail::prefetch(elements(ahead) + ahead.offset);
        }
        Link& leaf = children[i];
        auto const old_offset = leaf.offset;
        leaf.offset = (old_offset + 1) & child_mask;
        std::swap(elements(leaf)[old_offset], carried);
      }
    }
    else {
      for(auto i = last_child; i-- > first_child + 1;) {
        carried = shift_left(child(i), level - 1, 0, child_mask, std::move(carried));
      }
    }
    return shift_left(
        child(first_child),
        level - 1,
        a & child_mask,
        child_mask,
        std::move(carried));
  }

  // Shifts the elements of the leaf in slots [a, b] down by one slot,
  // putting value in slot b and returning the element that was in slot a.
  T shift_leaf_left(Link& leaf, std::size_t a, std::size_t b, T value) const {
    T* const e = elements(leaf);
    auto const last_slot = slot_mask(1);
    T result = std::move(e[a]);
    if(a <= b) {
      std::move(e + a + 1, e + b + 1, e + a);
    }
    else {
      std::move(e + a + 1, e + last_slot + 1, e + a);
      e[last_slot] = std::move(e[0]);
      std::move(e + 1, e + b + 1, e);
    }
    e[b] = std::move(value);
    return result;
  }

  // Moves count elements starting at src to start at dst, which is before
  // src, one run of elements that are next to each other at a time.
  void move_elements_down(std::size_t src, std::size_t count, std::size_t dst) {
    while(count > 0) {
      T *source, *source_begin, *source_end, *target, *target_begin, *target_end;
      locate_run(src, source, source_begin, source_end);
      locate_run(dst, target, target_begin, target_end);
      auto const n = std::min(
          {count,
           static_cast<std::size_t>(source_end - source),
           static_cast<std::size_t>(target_end - target)});
      std::move(source, source + n, target);
      src += n;
      dst += n;
      count -= n;
    }
  }

  // Moves count elements starting at src to start at dst, which is after
  // src, from the last backwards.
  void move_elements_up(std::size_t src, std::size_t count, std::size_t dst) {
    src += count;
    dst += count;
    while(count > 0) {
      T *source, *source_begin, *source_end, *target, *target_begin, *target_end;
      locate_run(src - 1, source, source_begin, source_end);
      locate_run(dst - 1, target, target_begin, target_end);
      auto const n = std::min(
          {count,
           static_cast<std::size_t>(source - source_begin) + 1,
           static_cast<std::size_t>(target - target_begin) + 1});
      std::move_backward(source - n + 1, source + 1, target + 1);
      src -= n;
      dst -= n;
      count -= n;
    }
  }

  std::vector<T> take_elements(std::size_t index, std::size_t count) {
    std::vector<T> taken;
    taken.reserve(count);
    while(count > 0) {
      T *ptr, *begin, *end;
      locate_run(index, ptr, begin, end);
      auto const n = std::min(count, static_cast<std::size_t>(end - ptr));
      taken.insert(
          taken.end(),
          std::make_move_iterator(ptr),
          std::make_move_iterator(ptr + n));
      index += n;
      count -= n;
    }
    return taken;
  }

  void put_elements(std::vector<T>& elements, std::size_t index) {
    std::size_t done = 0;
    while(done < elements.size()) {
      T *ptr, *begin, *end;
      locate_run(index + done, ptr, begin, end);
      auto const n = std::min(
          elements.size() - done,
          static_cast<std::size_t>(end - ptr));
      std::move(elements.begin() + done, elements.begin() + done + n, ptr);
      done += n;
    }
  }

  // Returns the index of the first element in [first, last) for which pred
  // is false, where pred is true for a prefix of the range, like
  // std::partition_point.
  template <typename Pred>
  difference_type partition_point_index(
      const_iterator first,
      const_iterator last,
      Pred const& pred) const {
    if(first.index_ == last.index_) {
      return first.index_;
    }
    return static_cast<difference_type>(search_indexes(
        root_,
        Levels,
        static_cast<std::size_t>(first.index_),
        static_cast<std::size_t>(last.index_),
        pred));
  }

  // Returns the first index in [lo, hi) of the node at the given level for
  // which pred is false, or hi if there isn't one. The indexes of the range
  // are in consecutive slots, except that they can wrap past the last slot
  // to the first. Searches whichever part holds the answer.
  template <typename Pred>
  std::size_t search_indexes(
      Link& node,
      unsigned level,
      std::size_t lo,
      std::size_t hi,
      Pred const& pred) const {
    if(lo == hi) {
      return lo;
    }
    auto const slots = slot_mask(level) + 1;
    auto const a = (lo + node.offset) & (slots - 1);
    auto const n = hi - lo;
    if(a + n <= slots) {
      return lo + (search_slots(node, level, a, a + n, pred) - a);
    }
    // The range wraps. If the first part is all true the answer is in the
    // second, which starts at slot 0.
    if(pred(slot_ref(node, level, slots - 1))) {
      return lo + (slots - a) + search_slots(node, level, 0, a + n - slots, pred);
    }
    return lo + (search_slots(node, level, a, slots, pred) - a);
  }

  // Returns the first slot in [a, b) of the node at the given level whose
  // element makes pred false, or b if there isn't one. The slots are in
  // the order of the sequence. Finds the child that holds it by searching
  // the last element in each child's part of the range, then searches that
  // child.
  template <typename Pred>
  std::size_t search_slots(
      Link& node,
      unsigned level,
      std::size_t a,
      std::size_t b,
      Pred const& pred) const {
    if(level == 1) {
      return search_leaf(node, a, b, pred);
    }
    auto const child_bits = node_bits(level - 1);
    auto first_child = a >> child_bits;
    auto end_child = ((b - 1) >> child_bits) + 1;
    auto const last_child_slot = [&](std::size_t child) {
      return std::min(b, (child + 1) << child_bits) - 1;
    };
    // Find the first child whose last element makes pred false.
    for(auto len = end_child - first_child; len > 0;) {
      auto const half = len / 2;
      auto const middle = first_child + half;
      if(pred(slot_ref(node, level, last_child_slot(middle)))) {
        first_child = middle + 1;
        len -= half + 1;
      }
      else {
        len = half;
      }
    }
    if(first_child == end_child) {
      return b;
    }
    auto const child_start = first_child << child_bits;
    auto const lo = std::max(a, child_start) - child_start;
    auto const hi = std::min(b, (first_child + 1) << child_bits) - child_start;
    BOOST_ASSERT(links(node)[first_child].ptr);
    return child_start +
           search_indexes(links(node)[first_child], level - 1, lo, hi, pred);
  }

  // Returns the first slot in [a, b) of a leaf whose element makes pred
  // false, or b if there isn't one. While each probe is compared, the
  // elements for both possible next probes are prefetched.
  template <typename Pred>
  std::size_t search_leaf(Link& leaf, std::size_t a, std::size_t b, Pred const& pred) const {
    T const* const e = elements(leaf);
    auto first = a;
    for(auto len = b - a; len > 0;) {
      auto const half = len / 2;
      detail::prefetch(e + first + half / 2);
      auto const right = half + 1 + (len - half - 1) / 2;
      if(right < len) {
        detail::prefetch(e + first + right);
      }
      auto const middle = first + half;
      if(pred(e[middle])) {
        first = middle + 1;
        len -= half + 1;
      }
      else {
        len = half;
      }
    }
    return first;
  }

  // Mutable so that searches, which don't change the contents, can pass it as
  // the node to search like any other.
  mutable Link root_;
  std::size_t leaf_serial_ = 0;
  std::size_t size_ = 0;
  // The number of leaves that are allocated.
  std::size_t leaves_ = 0;
  unsigned log_fan_out_ = kInitialLogFanOut;
};

} // namespace fsdb
#endif // FSDB_GOODRICHTREE_HPP
