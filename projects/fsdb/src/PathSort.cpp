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
#include "PathSort.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

#include <boost/assert.hpp>

#include "daily/algorithm/ParallelSort.hpp"
#include "fsdb/Database.hpp"

#include "Access.hpp"
#include "Rows.hpp"

namespace fsdb::detail {

namespace {

constexpr std::uint32_t kNotDirectory = ~0u;

// Groups are sorted in batches of about this many records, or more when there
// are enough records to give each thread several batches.
constexpr std::size_t kMinBatchSize = 4096;

// The record is kept as its row, which the names are read from, and its id
// is worked out from the row at the end. That keeps a node to 16 bytes.
struct Node {
  Row const* row;
  // The record's slot if it's a directory, so its children can be found.
  std::uint32_t directory;
  // Whether the record is one of those being sorted, rather than a directory
  // above them that's only needed for the walk.
  bool sorted;
};

// A function object rather than a function, so that std::sort can inline it.
struct NameLess {
  bool operator()(Node const& a, Node const& b) const {
    return NamePool::name_at(base, a.row->name) <
           NamePool::name_at(base, b.row->name);
  }
  char const* base;
};

// Siblings never have the same name, so sorting them by name gives the one
// order RecordComparePath does.
void sort_group(NamePool const& names, Node* begin, Node* end) {
  std::sort(begin, end, NameLess{names.base()});
  BOOST_ASSERT_MSG(
      std::adjacent_find(
          begin,
          end,
          [&names](Node const& a, Node const& b) {
            return names.name(a.row->name) == names.name(b.row->name);
          }) == end,
      "Siblings have the same name");
}

} // namespace

void sort_by_path(Database const& db, Span<Record> records, Executor& executor) {
  if(records.size() < 2) {
    return;
  }

  // Directory slots index the vectors below.
  Table const& directories = Access::directories(db);
  NamePool const& names = Access::names(db);
  std::uint32_t const root = Access::kRootSlot;
  std::uint32_t const num_ids = directories.end_slot();
  Rows const rows(db);
  auto const parent_of = [&](Record record) {
    return Access::slot(rows.parent(record));
  };
  auto const parent_of_directory = [&](std::uint32_t directory) {
    return Access::slot(directories.parent(directory));
  };

  auto const directory_of = [](Record record) {
    return record.is_directory() ? Access::slot(record) : kNotDirectory;
  };

  // Find the directories above the records that aren't among them. Each one
  // is visited once, so this is linear in the records plus those directories.
  enum : std::uint8_t { kAbsent, kSorted, kAncestor };
  std::vector<std::uint8_t> state(num_ids, kAbsent);
  for(Record record : records) {
    if(auto directory = directory_of(record); directory != kNotDirectory) {
      state[directory] = kSorted;
    }
  }

  std::vector<std::uint32_t> ancestors;
  for(Record const record : records) {
    for(std::uint32_t parent = parent_of(record);
        parent != root && state[parent] == kAbsent;
        parent = parent_of_directory(parent)) {
      state[parent] = kAncestor;
      ancestors.push_back(parent);
    }
  }

  // Group the records and the ancestors by parent with a counting sort. Counts
  // go two places along, so that after the prefix sum offsets[p + 1] is where
  // p's group starts. Placing the nodes advances it to where p's group ends,
  // which leaves p's group in [offsets[p], offsets[p + 1]).
  std::vector<std::size_t> offsets(static_cast<std::size_t>(num_ids) + 2, 0);
  for(Record record : records) {
    ++offsets[parent_of(record) + 2];
  }
  for(std::uint32_t ancestor : ancestors) {
    ++offsets[parent_of_directory(ancestor) + 2];
  }
  for(std::size_t i = 1; i < offsets.size(); ++i) {
    offsets[i] += offsets[i - 1];
  }

  std::vector<Node> nodes(records.size() + ancestors.size());
  for(Record record : records) {
    nodes[offsets[parent_of(record) + 1]++] = {
        .row = rows.row(record),
        .directory = directory_of(record),
        .sorted = true};
  }
  for(std::uint32_t ancestor : ancestors) {
    nodes[offsets[parent_of_directory(ancestor) + 1]++] = {
        .row = &directories.row(ancestor),
        .directory = ancestor,
        .sorted = false};
  }

  auto group_begin = [&](std::uint32_t directory) {
    return nodes.data() + offsets[directory];
  };
  auto group_end = [&](std::uint32_t directory) {
    return nodes.data() + offsets[directory + 1];
  };

  // Each group is sorted independently. Most groups are small, so they're
  // handed out in batches of consecutive groups with about the same number of
  // nodes in each.
  std::size_t const threads = std::max(1u, std::thread::hardware_concurrency());
  std::size_t const batch_size = std::max(
      kMinBatchSize,
      nodes.size() / (threads * 4));
  daily::detail::TaskGroup tasks;
  auto const submit_batch = [&](std::uint32_t first, std::uint32_t last) {
    tasks.submit(executor, [=, &names, &group_begin, &group_end] {
      for(std::uint32_t directory = first; directory != last; ++directory) {
        sort_group(names, group_begin(directory), group_end(directory));
      }
    });
  };

  std::uint32_t batch_first = 0;
  for(std::uint32_t directory = 0; directory != num_ids; ++directory) {
    if(offsets[directory + 1] - offsets[batch_first] >= batch_size) {
      submit_batch(batch_first, directory + 1);
      batch_first = directory + 1;
    }
  }
  if(batch_first != num_ids) {
    submit_batch(batch_first, num_ids);
  }
  tasks.wait();

  // Walk down from the root, writing out each record before the records in
  // its group, if it has one.
  struct Frame {
    Node const* next;
    Node const* end;
  };
  std::vector<Frame> stack{{.next = group_begin(root), .end = group_end(root)}};
  auto out = records.begin();
  while(!stack.empty()) {
    Frame& top = stack.back();
    if(top.next == top.end) {
      stack.pop_back();
      continue;
    }

    Node const& node = *top.next++;
    if(node.sorted) {
      *out++ = rows.record(node.row);
    }
    if(node.directory != kNotDirectory &&
       group_begin(node.directory) != group_end(node.directory)) {
      stack.push_back(
          {.next = group_begin(node.directory), .end = group_end(node.directory)});
    }
  }
  BOOST_ASSERT(out == records.end());
}

} // namespace fsdb::detail
