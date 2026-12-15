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
#include "fsdb/detail/NamePool.hpp"

#include <algorithm>
#include <boost/container_hash/hash.hpp>
#include <boost/unordered/unordered_flat_set.hpp>
#include <cstring>

namespace fsdb::detail {

// A set of ids that's looked up by the names they stand for.
struct NamePool::Index {
  struct Hash {
    using is_transparent = void;
    NamePool const* pool;
    std::size_t operator()(StringView name) const {
      return boost::hash<StringView>()(name);
    }
    std::size_t operator()(NameId id) const {
      return (*this)(pool->name(id));
    }
  };

  struct Equal {
    using is_transparent = void;
    NamePool const* pool;
    StringView view(StringView name) const {
      return name;
    }
    StringView view(NameId id) const {
      return pool->name(id);
    }
    template <typename A, typename B>
    bool operator()(A const& a, B const& b) const {
      return view(a) == view(b);
    }
  };

  explicit Index(NamePool const* pool)
      : ids(0, Hash{pool}, Equal{pool}) {
  }

  boost::unordered_flat_set<NameId, Hash, Equal> ids;
};

NamePool::NamePool(std::size_t capacity)
    : memory_(std::min(capacity, kMaxCapacity))
    , chars_(memory_.region())
    , index_(std::make_unique<Index>(this)) {
  reset();
}

NamePool::~NamePool() = default;

NameId NamePool::intern(StringView name) {
  if(name.empty()) {
    return kEmpty;
  }
  if(auto const found = index_->ids.find(name); found != index_->ids.end()) {
    ++header(entry(*found)).count;
    return *found;
  }

  std::size_t const bytes = static_cast<std::size_t>(units(name.size())) * kUnit;
  if(name.size() > kMaxLength || bytes > chars_.max_size() - chars_.size()) {
    return kNoRoom;
  }
  // The name may be in chars_, which doesn't move as it grows, so it's still
  // there to copy from.
  NameId const id = id_end();
  chars_.resize(chars_.size() + bytes);
  char* const at = entry(id);
  header(at) = {
      .count = 1,
      .length = static_cast<std::uint16_t>(name.size()),
      .padding = 0};
  std::memcpy(at + sizeof(Header), name.data(), name.size());
  index_->ids.insert(id);
  ++live_;
  return id;
}

void NamePool::release(NameId id) {
  if(id == kEmpty) {
    return;
  }
  BOOST_ASSERT(count(id) > 0);
  if(--header(entry(id)).count == 0) {
    bury(id);
  }
}

NameId NamePool::find(StringView name) const {
  if(name.empty()) {
    return kEmpty;
  }
  auto const found = index_->ids.find(name);
  return found == index_->ids.end() ? kNoRoom : *found;
}

void NamePool::bury(NameId id) {
  index_->ids.erase(id);
  dead_bytes_ += static_cast<std::size_t>(next(id) - id) * kUnit;
  --live_;
}

std::vector<NameId> NamePool::compact() {
  std::vector<NameId> to(id_end(), kEmpty);
  // Live names keep their order, so each moves down, never up, and can be
  // moved in place.
  NameId out = units(0);
  for(NameId id = units(0); id != id_end();) {
    NameId const after = next(id);
    if(count(id) > 0) {
      if(out != id) {
        std::memmove(entry(out), entry(id), static_cast<std::size_t>(after - id) * kUnit);
      }
      to[id] = out;
      out += after - id;
    }
    id = after;
  }
  chars_.resize(static_cast<std::size_t>(out) * kUnit);
  dead_bytes_ = 0;
  rebuild_index();
  return to;
}

void NamePool::shrink_to_fit() {
  chars_.shrink_to_fit();
}

void NamePool::clear_counts() {
  for(NameId id = units(0); id != id_end(); id = next(id)) {
    header(entry(id)).count = 0;
  }
}

void NamePool::finish_counting() {
  live_ = 0;
  dead_bytes_ = 0;
  for(NameId id = units(0); id != id_end(); id = next(id)) {
    if(count(id) > 0) {
      ++live_;
    }
    else {
      dead_bytes_ += static_cast<std::size_t>(next(id) - id) * kUnit;
    }
  }
  rebuild_index();
}

void NamePool::rebuild_index() {
  index_->ids.clear();
  index_->ids.reserve(live_);
  for(NameId id = units(0); id != id_end(); id = next(id)) {
    if(count(id) > 0) {
      index_->ids.insert(id);
    }
  }
}

void NamePool::reset() {
  // Just the empty name, at id 0.
  chars_.clear();
  chars_.resize(kUnit);
  header(entry(kEmpty)) = {.count = 0, .length = 0, .padding = 0};
  live_ = 0;
  dead_bytes_ = 0;
  index_->ids.clear();
}

} // namespace fsdb::detail
