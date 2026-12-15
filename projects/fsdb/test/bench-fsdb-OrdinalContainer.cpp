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

// Benchmarks candidate containers for Ordinal storage.
//
// An Ordinal is a sorted list of references to records, ordered by some
// attribute (name, size, path, ...), that is kept up to date as files are
// added, removed and changed on a live filesystem. This benchmark replays the
// operations performed in Ordinals.cpp against a synthetic filesystem of up
// to 10 million records so that different containers can be compared.
//
// To benchmark another container, specialise ContainerOps if the generic
// implementation doesn't fit and add a register_container call in main.
// Containers that aren't sequences, such as sorted sets, only run the
// benchmarks that don't need positional access.
//
// Benchmark names are <operation>/<ordering>/<container>/<records>, so for
// example --benchmark_filter='AddRemove/name/.*/1000000' compares all
// containers for name ordinal churn on 1M records.
#include <absl/container/btree_set.h>
#include <benchmark/benchmark.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <iterator>
#include <map>
#include <random>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "RecordCompare.hpp"
#include "daily/container/SegmentedSequence.hpp"
#include "daily/container/TieredSequence.hpp"

#include "AllocationTracker.hpp"

namespace {

// Records sizes to benchmark. Large sizes take a while to set up, use
// --benchmark_filter to select a subset.
constexpr std::array<std::int64_t, 3> kRecordCounts = {100'000, 1'000'000, 10'000'000};

// Records that exist in the filesystem but not in the container. Used as a
// source of new records for add/remove churn and bulk merges.
constexpr std::size_t kPoolSize = std::size_t{256} * 1024;

// Number of records added at once by a bulk add, from a single large
// directory up to a large chunk of a filesystem arriving from the collector.
constexpr std::array<std::int64_t, 3> kBulkAddCounts = {1024, 16 * 1024LL, 256 * 1024LL};

// Work done by the Memory benchmark before measuring memory after churn and
// after directory moves. Fixed rather than time based so that results are
// repeatable. This is enough to reach a steady state for 1M records, not
// 10M, but running vector to steady state on 10M records takes hours.
constexpr std::size_t kMemoryChurnOperations = 100'000;
constexpr std::size_t kMemoryMoveOperations = 2'000;
constexpr std::size_t kMemoryMoveBlockSize = 1024;

// -----------------------------------------------------------------------------
// Synthetic filesystem

// Stands in for fsdb::Record. Kept small and trivially copyable, names live
// in a shared arena.
struct FakeRecord {
  std::uint32_t name_offset;
  std::uint16_t name_length;
  std::uint64_t size;
  // Position in a path-like ordering. Directory moves rewrite this for every
  // record in the moved block.
  double key;
};

using RecordPtr = FakeRecord*;

class FakeFileSystem {
 public:
  static FakeFileSystem& instance() {
    static FakeFileSystem fs;
    return fs;
  }

  // Ensures at least count records exist. Generation is deterministic and
  // append only so the first n records are always the same.
  void ensure(std::size_t count) {
    while(records_.size() < count) {
      generate_one();
    }
  }

  RecordPtr record(std::size_t index) {
    return &records_[index];
  }

  std::string_view name(FakeRecord const& rec) const {
    return {names_.data() + rec.name_offset, rec.name_length};
  }

 private:
  FakeFileSystem() = default;

  void generate_one() {
    std::string name = generate_name();
    FakeRecord rec;
    rec.name_offset = static_cast<std::uint32_t>(names_.size());
    rec.name_length = static_cast<std::uint16_t>(name.size());
    rec.size = generate_size();
    rec.key = static_cast<double>(records_.size());
    names_.insert(names_.end(), name.begin(), name.end());
    records_.push_back(rec);
  }

  template <std::size_t N>
  std::string_view pick(std::array<std::string_view, N> const& from, double skew) {
    // Skews selection towards the front of the list.
    double u = std::uniform_real_distribution<double>(0, 1)(rng_);
    auto idx = static_cast<std::size_t>(std::pow(u, skew) * N);
    return from[std::min(idx, N - 1)];
  }

  std::string generate_name() {
    static constexpr std::array<std::string_view, 48> kCommonNames = {
        "index.js",
        ".DS_Store",
        "package.json",
        "README.md",
        "__init__.py",
        "LICENSE",
        "Makefile",
        "CMakeLists.txt",
        ".gitignore",
        "Info.plist",
        "Contents",
        "Resources",
        "index.d.ts",
        "main.cpp",
        "config.yaml",
        "en.lproj",
        "Localizable.strings",
        "CHANGELOG.md",
        "setup.py",
        "BUILD",
        "lib",
        "src",
        "include",
        "test",
        "tests",
        "docs",
        "bin",
        "build",
        "node_modules",
        "dist",
        "assets",
        "images",
        "utils.js",
        "types.ts",
        "style.css",
        "Cargo.toml",
        "go.mod",
        "pom.xml",
        "manifest.json",
        "icon.png",
        "thumbs.db",
        "desktop.ini",
        "HEAD",
        "config",
        "description",
        "packed-refs",
        "Podfile",
        "Gemfile"};
    static constexpr std::array<std::string_view, 64> kWords = {
        "report",  "data",    "image",   "backup",   "final",    "draft",
        "project", "notes",   "invoice", "photo",    "video",    "music",
        "test",    "util",    "helper",  "manager",  "service",  "client",
        "server",  "config",  "model",   "view",     "control",  "widget",
        "layout",  "render",  "buffer",  "stream",   "parser",   "lexer",
        "token",   "cache",   "index",   "record",   "table",    "query",
        "result",  "summary", "budget",  "meeting",  "resume",   "letter",
        "archive", "export",  "import",  "sample",   "template", "theme",
        "font",    "shader",  "texture", "mesh",     "scene",    "level",
        "player",  "network", "socket",  "thread",   "worker",   "queue",
        "event",   "handler", "schema",  "migration"};
    static constexpr std::array<std::string_view, 32> kExtensions = {
        ".txt",  ".cpp",    ".h",   ".js",    ".py",    ".json", ".png",
        ".jpg",  ".md",     ".o",   ".dylib", ".plist", ".xml",  ".html",
        ".css",  ".swift",  ".rs",  ".go",    ".log",   ".dat",  ".ts",
        ".java", ".class",  ".pdf", ".docx",  ".xlsx",  ".mp3",  ".mp4",
        ".zip",  ".tar.gz", ".hpp", ""};
    static constexpr std::array<std::string_view, 4> kSeparators = {
        "",
        "_",
        "-",
        " "};

    std::string name;
    int const category = std::uniform_int_distribution<int>(0, 99)(rng_);
    if(category < 10) {
      name = pick(kCommonNames, 2.0);
    }
    else if(category < 60) {
      int const words = std::uniform_int_distribution<int>(1, 3)(rng_);
      auto const separator = pick(kSeparators, 1.0);
      for(int i = 0; i < words; ++i) {
        if(i > 0) {
          name += separator;
        }
        std::size_t const start = name.size();
        name += pick(kWords, 1.0);
        int const casing = std::uniform_int_distribution<int>(0, 9)(rng_);
        if(casing < 3) {
          name[start] = static_cast<char>(std::toupper(name[start]));
        }
        else if(casing == 3) {
          for(std::size_t c = start; c < name.size(); ++c) {
            name[c] = static_cast<char>(std::toupper(name[c]));
          }
        }
      }
      if(std::uniform_int_distribution<int>(0, 3)(rng_) == 0) {
        name += std::to_string(std::uniform_int_distribution<int>(0, 999)(rng_));
      }
      name += pick(kExtensions, 1.5);
    }
    else if(category < 80) {
      static constexpr std::array<char const*, 6> kPatterns = {
          "IMG_%04d.JPG",
          "DSC%05d.jpg",
          "Screenshot %d.png",
          "part-%05d",
          "%d.log",
          "frame%06d.exr"};
      std::array<char, 64> buffer;
      auto pattern = kPatterns[std::uniform_int_distribution<std::size_t>(
          0,
          kPatterns.size() - 1)(rng_)];
      std::snprintf(
          buffer.data(),
          buffer.size(),
          pattern,
          std::uniform_int_distribution<int>(0, 99999)(rng_));
      name = buffer.data();
    }
    else {
      // Content addressed names such as git objects and caches.
      static constexpr std::string_view kHex = "0123456789abcdef";
      int length = std::uniform_int_distribution<int>(8, 40)(rng_);
      for(int i = 0; i < length; ++i) {
        name += kHex[std::uniform_int_distribution<int>(0, 15)(rng_)];
      }
    }
    return name;
  }

  std::uint64_t generate_size() {
    if(std::uniform_int_distribution<int>(0, 99)(rng_) < 5) {
      return 0;
    }
    // Log-normal centred around 8KiB, capped at 1TiB.
    double size = std::exp(std::normal_distribution<double>(9.0, 2.5)(rng_));
    return static_cast<std::uint64_t>(std::min(size, 1099511627776.0));
  }

  std::mt19937_64 rng_{0xF5DB};
  std::deque<FakeRecord> records_;
  std::vector<char> names_;
};

// -----------------------------------------------------------------------------
// Orderings. These mirror the fsdb comparators, including the indirection
// through the record.

struct CompareName {
  static constexpr char const* kLabel = "name";

  // Whether a is before, equivalent to or after b.
  fsdb::RecordOrdering compare(RecordPtr a, RecordPtr b) const {
    auto const& fs = FakeFileSystem::instance();
    auto const va = fs.name(*a);
    auto const vb = fs.name(*b);
    auto const count = std::min(va.size(), vb.size());
    for(std::size_t i = 0; i < count; ++i) {
      auto ca = std::toupper(static_cast<unsigned char>(va[i]));
      auto cb = std::toupper(static_cast<unsigned char>(vb[i]));
      if(ca != cb) {
        return ca < cb ? fsdb::RecordOrdering::less : fsdb::RecordOrdering::greater;
      }
    }
    return va.size() <=> vb.size();
  }

  bool operator()(RecordPtr a, RecordPtr b) const {
    return compare(a, b) < 0;
  }
};

struct CompareSize {
  static constexpr char const* kLabel = "size";

  fsdb::RecordOrdering compare(RecordPtr a, RecordPtr b) const {
    return a->size <=> b->size;
  }

  bool operator()(RecordPtr a, RecordPtr b) const {
    return a->size < b->size;
  }
};

// An ordering with ties between records ordered by address, which makes every
// record's position unique, so that searching for a record finds it exactly
// rather than the first of the records equivalent to it.
template <typename Base>
struct TieBroken {
  using Base_ = Base;
  bool operator()(RecordPtr a, RecordPtr b) const {
    Base base;
    if constexpr(requires { base.compare(a, b); }) {
      // One comparison tells before, equivalent and after apart.
      auto const result = base.compare(a, b);
      return result < 0 || (result == 0 && std::less<RecordPtr>{}(a, b));
    }
    else {
      if(base(a, b)) {
        return true;
      }
      if(base(b, a)) {
        return false;
      }
      return std::less<RecordPtr>{}(a, b);
    }
  }
};

// The same ordering, searched for as a whole rather than for the key and then
// the address.
template <typename Base>
struct TieBrokenComposite : TieBroken<Base> {
  static constexpr bool kCompositeSearch = true;
};

struct CompareNameTied : TieBroken<CompareName> {
  static constexpr char const* kLabel = "nameTied";
};

struct CompareSizeTied : TieBroken<CompareSize> {
  static constexpr char const* kLabel = "sizeTied";
};

struct CompareNameTiedC : TieBrokenComposite<CompareName> {
  static constexpr char const* kLabel = "nameTiedC";
};

struct CompareSizeTiedC : TieBrokenComposite<CompareSize> {
  static constexpr char const* kLabel = "sizeTiedC";
};

struct CompareKey {
  static constexpr char const* kLabel = "path";

  bool operator()(RecordPtr a, RecordPtr b) const {
    return a->key < b->key;
  }
};

// Returns the first count records sorted by Compare. Results are cached
// because sorting 10M records by name takes several seconds.
template <typename Compare>
std::vector<RecordPtr> const& sorted_records(std::size_t count) {
  static std::map<std::size_t, std::vector<RecordPtr>> cache;
  auto& sorted = cache[count];
  if(sorted.empty()) {
    auto& fs = FakeFileSystem::instance();
    fs.ensure(count + kPoolSize);
    sorted.reserve(count);
    for(std::size_t i = 0; i < count; ++i) {
      sorted.push_back(fs.record(i));
    }
    std::sort(sorted.begin(), sorted.end(), Compare{});
  }
  return sorted;
}

// The first count records in generation order. Unlike sorted_records this
// doesn't depend on any record attributes, so it's safe to use while the
// attributes are being modified.
std::vector<RecordPtr> const& unsorted_records(std::size_t count) {
  static std::map<std::size_t, std::vector<RecordPtr>> cache;
  auto& records = cache[count];
  if(records.empty()) {
    auto& fs = FakeFileSystem::instance();
    fs.ensure(count + kPoolSize);
    records.reserve(count);
    for(std::size_t i = 0; i < count; ++i) {
      records.push_back(fs.record(i));
    }
  }
  return records;
}

std::vector<RecordPtr> pool_records(std::size_t count) {
  auto& fs = FakeFileSystem::instance();
  fs.ensure(count + kPoolSize);
  std::vector<RecordPtr> pool;
  pool.reserve(kPoolSize);
  for(std::size_t i = 0; i < kPoolSize; ++i) {
    pool.push_back(fs.record(count + i));
  }
  return pool;
}

// -----------------------------------------------------------------------------
// Container adapters

template <typename Container>
struct ContainerOps {
  using iterator = Container::iterator;
  // Whether lower_bound and upper_bound use the container's own search
  // rather than the standard algorithms.
  static constexpr bool kHasOwnSearch = false;
  // Whether the container is a sequence with random access iterators,
  // push_back, mutable elements and rotate, rather than a sorted set.
  static constexpr bool kIsSequence = true;

  template <typename Iterator>
  static void assign(Container& c, Iterator first, Iterator last) {
    c.assign(first, last);
  }

  template <typename Compare>
  static iterator lower_bound(
      Container&,
      iterator first,
      iterator last,
      RecordPtr value,
      Compare compare) {
    return std::lower_bound(first, last, value, compare);
  }

  template <typename Compare>
  static iterator upper_bound(
      Container&,
      iterator first,
      iterator last,
      RecordPtr value,
      Compare compare) {
    return std::upper_bound(first, last, value, compare);
  }

  static iterator insert(Container& c, iterator pos, RecordPtr value) {
    return c.insert(pos, value);
  }

  static iterator erase(Container& c, iterator pos) {
    return c.erase(pos);
  }

  static void rotate(Container&, iterator first, iterator middle, iterator last) {
    std::rotate(first, middle, last);
  }
};

template <std::size_t SplitThreshold, std::size_t MergeThreshold>
struct ContainerOps<daily::SegmentedSequence<RecordPtr, SplitThreshold, MergeThreshold>> {
  using Container = daily::SegmentedSequence<RecordPtr, SplitThreshold, MergeThreshold>;
  using iterator = Container::iterator;
  static constexpr bool kHasOwnSearch = true;
  static constexpr bool kIsSequence = true;

  template <typename Iterator>
  static void assign(Container& c, Iterator first, Iterator last) {
    c.assign(first, last);
  }

  template <typename Compare>
  static iterator lower_bound(
      Container& c,
      iterator first,
      iterator last,
      RecordPtr value,
      Compare compare) {
    return c.lower_bound(first, last, value, compare);
  }

  template <typename Compare>
  static iterator upper_bound(
      Container& c,
      iterator first,
      iterator last,
      RecordPtr value,
      Compare compare) {
    return c.upper_bound(first, last, value, compare);
  }

  static iterator insert(Container& c, iterator pos, RecordPtr value) {
    return c.insert(pos, value);
  }

  static iterator erase(Container& c, iterator pos) {
    return c.erase(pos);
  }

  static void rotate(Container& c, iterator first, iterator middle, iterator last) {
    c.rotate(first, middle, last);
  }
};

template <std::size_t SegmentSize>
struct ContainerOps<daily::TieredSequence<RecordPtr, SegmentSize>> {
  using Container = daily::TieredSequence<RecordPtr, SegmentSize>;
  using iterator = Container::iterator;
  static constexpr bool kHasOwnSearch = true;
  static constexpr bool kIsSequence = true;

  template <typename Iterator>
  static void assign(Container& c, Iterator first, Iterator last) {
    c.assign(first, last);
  }

  template <typename Compare>
  static iterator lower_bound(
      Container& c,
      iterator first,
      iterator last,
      RecordPtr value,
      Compare compare) {
    return c.lower_bound(first, last, value, compare);
  }

  template <typename Compare>
  static iterator upper_bound(
      Container& c,
      iterator first,
      iterator last,
      RecordPtr value,
      Compare compare) {
    return c.upper_bound(first, last, value, compare);
  }

  static iterator insert(Container& c, iterator pos, RecordPtr value) {
    return c.insert(pos, value);
  }

  static iterator erase(Container& c, iterator pos) {
    return c.erase(pos);
  }

  static void rotate(Container& c, iterator first, iterator middle, iterator last) {
    c.rotate(first, middle, last);
  }
};

// A sorted set. Elements can't be modified in place and there is no
// positional access, so searches are over the whole set: the benchmarks only
// search ranges that end at end() and whose result can't precede the start.
template <typename Compare>
struct ContainerOps<absl::btree_multiset<RecordPtr, Compare>> {
  using Container = absl::btree_multiset<RecordPtr, Compare>;
  using iterator = Container::iterator;
  static constexpr bool kHasOwnSearch = true;
  static constexpr bool kIsSequence = false;

  template <typename Iterator>
  static void assign(Container& c, Iterator first, Iterator last) {
    c.clear();
    c.insert(first, last);
  }

  template <typename AnyCompare>
  static iterator lower_bound(Container& c, iterator, iterator, RecordPtr value, AnyCompare) {
    return c.lower_bound(value);
  }

  template <typename AnyCompare>
  static iterator upper_bound(Container& c, iterator, iterator, RecordPtr value, AnyCompare) {
    return c.upper_bound(value);
  }

  // The position is only a hint, the set keeps itself sorted.
  static iterator insert(Container& c, iterator pos, RecordPtr value) {
    return c.insert(pos, value);
  }

  static iterator erase(Container& c, iterator pos) {
    return c.erase(pos);
  }
};

// Container families map an ordering to the container type for it. Sets
// include the comparison in their type, sequences don't.
template <typename Compare>
using VectorFor = std::vector<RecordPtr>;
template <typename Compare>
using DequeFor = std::deque<RecordPtr>;
template <typename Compare>
using SegmentedSequenceFor = daily::SegmentedSequence<RecordPtr>;
template <typename Compare>
using TieredSequenceFor = daily::TieredSequence<RecordPtr>;
// SegmentedSequence with a different segment size, and the default merge
// threshold of a quarter of it.
template <std::size_t SplitThreshold>
struct SegmentedSequenceSized {
  template <typename Compare>
  using For = daily::SegmentedSequence<RecordPtr, SplitThreshold>;
};
template <std::size_t SegmentSize>
struct TieredSequenceSized {
  template <typename Compare>
  using For = daily::TieredSequence<RecordPtr, SegmentSize>;
};
template <typename Compare>
using BtreeFor = absl::btree_multiset<RecordPtr, Compare>;

// -----------------------------------------------------------------------------
// Helpers shared by the benchmarks

template <typename Container, typename Compare>
Container make_container(std::size_t count) {
  auto const& sorted = sorted_records<Compare>(count);
  Container c;
  ContainerOps<Container>::assign(c, sorted.begin(), sorted.end());
  return c;
}

// Equivalent of GenericOrdinal::find: binary search to the first equivalent
// record, then a linear scan for the exact record.
// Whether a record's position in the ordering is unique, because ties are
// ordered by address.
template <typename Compare>
concept TieOrdered = requires { typename Compare::Base_; };

template <typename Compare>
concept CompositeSearch = requires { Compare::kCompositeSearch; };

// For an ordering with ties ordered by address, the position at which rec is
// or belongs. The records before it are those that come before rec by the
// ordering and, if they tie with it, have lower addresses. The search is for
// the key alone to start with, which only needs the ordering's comparison
// once per probe, then looks along the equivalent records, trying a few
// before galloping, and comparing addresses without the ordering wherever
// that decides it.
//
// If rec is known to be in the container, every record from the first
// equivalent one to rec itself is equivalent to it, so the first few can be
// passed with just the addresses, without reading the records.
template <typename Container, typename Compare, bool Present>
Container::iterator tied_position(Container& c, RecordPtr rec) {
  using Base = Compare::Base_;
  using Ops = ContainerOps<Container>;
  struct Precedes {
    // Everything from the first equivalent record on is at least equal in
    // key, so a record precedes rec if it has a lower address and doesn't
    // have a greater key.
    bool operator()(RecordPtr p, RecordPtr target) const {
      return std::less<RecordPtr>{}(p, target) && !Base{}(target, p);
    }
  };
  Precedes const precedes;

  auto it = Ops::lower_bound(c, c.begin(), c.end(), rec, Base{});
  auto const end = c.end();
  for(int i = 0; i < 8; ++i) {
    if constexpr(Present) {
      if(!std::less<RecordPtr>{}(*it, rec)) {
        return it;
      }
    }
    else {
      if(it == end || !precedes(*it, rec)) {
        return it;
      }
    }
    ++it;
  }

  // Gallop to a record that doesn't precede rec, then search the last step.
  std::ptrdiff_t step = 1;
  auto remaining = end - it;
  while(step <= remaining) {
    auto const probe = it + (step - 1);
    if(!precedes(*probe, rec)) {
      return Ops::lower_bound(c, it, probe, rec, precedes);
    }
    it = probe + 1;
    remaining -= step;
    step *= 2;
  }
  return Ops::lower_bound(c, it, end, rec, precedes);
}

// Where a new record goes: after the records equivalent to it, or at its
// exact position if the ordering has none.
template <typename Container, typename Compare>
Container::iterator insertion_point(Container& c, RecordPtr rec) {
  if constexpr(CompositeSearch<Compare>) {
    return ContainerOps<Container>::lower_bound(c, c.begin(), c.end(), rec, Compare{});
  }
  else if constexpr(TieOrdered<Compare>) {
    return tied_position<Container, Compare, false>(c, rec);
  }
  else {
    return ContainerOps<Container>::upper_bound(c, c.begin(), c.end(), rec, Compare{});
  }
}

template <typename Container, typename Compare>
Container::iterator find_record(Container& c, RecordPtr rec) {
  if constexpr(CompositeSearch<Compare>) {
    return ContainerOps<Container>::lower_bound(c, c.begin(), c.end(), rec, Compare{});
  }
  else if constexpr(TieOrdered<Compare>) {
    auto it = tied_position<Container, Compare, true>(c, rec);
    BOOST_ASSERT(*it == rec);
    return it;
  }
  auto it = ContainerOps<Container>::lower_bound(c, c.begin(), c.end(), rec, Compare{});
  while(*it != rec) {
    ++it;
  }
  return it;
}

// Fails the benchmark if the container was corrupted along the way so that
// a broken container can't report a good time.
template <typename Container, typename Compare>
bool verify(benchmark::State& state, Container const& c, std::size_t expected_size) {
  std::size_t count = 0;
  for(auto it = c.begin(); it != c.end(); ++it) {
    ++count;
  }
  if(count != expected_size || c.size() != expected_size) {
    state.SkipWithError("Container size is wrong after benchmark");
    return false;
  }
  if(!std::is_sorted(c.begin(), c.end(), Compare{})) {
    state.SkipWithError("Container is not sorted after benchmark");
    return false;
  }
  return true;
}

// -----------------------------------------------------------------------------
// Benchmarks

// Ordinal::prepare: build the ordinal from an already sorted list.
template <typename Container, typename Compare>
void bm_build(benchmark::State& state) {
  auto const count = static_cast<std::size_t>(state.range(0));
  auto const& sorted = sorted_records<Compare>(count);
  for(auto _ : state) {
    Container c;
    ContainerOps<Container>::assign(c, sorted.begin(), sorted.end());
    benchmark::DoNotOptimize(c);
  }
  state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations() * count));
}

// Full traversal, for example rebasing records or scanning for matches.
template <typename Container, typename Compare>
void bm_iterate(benchmark::State& state) {
  auto const count = static_cast<std::size_t>(state.range(0));
  auto const c = make_container<Container, Compare>(count);
  for(auto const _ : state) {
    std::uint64_t total = 0;
    for(RecordPtr rec : c) {
      total += rec->size;
    }
    benchmark::DoNotOptimize(total);
  }
  state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations() * count));
}

// Random positional access, with operator[] and with a random access
// iterator offset from begin(). Both load the record so that the access
// can't be optimised away.
template <typename Container, typename Compare, bool Subscript>
void bm_random_access(benchmark::State& state) {
  auto const count = static_cast<std::size_t>(state.range(0));
  auto c = make_container<Container, Compare>(count);
  std::mt19937_64 rng(1);
  std::vector<std::size_t> indices(4096);
  for(auto& index : indices) {
    index = rng() % count;
  }

  std::size_t i = 0;
  for(auto const _ : state) {
    auto const index = indices[i++ % indices.size()];
    RecordPtr rec;
    if constexpr(Subscript) {
      rec = c[index];
    }
    else {
      rec = *(c.begin() + static_cast<std::ptrdiff_t>(index));
    }
    benchmark::DoNotOptimize(rec);
  }
}

// GenericOrdinal::find for random records.
template <typename Container, typename Compare>
void bm_find(benchmark::State& state) {
  auto const count = static_cast<std::size_t>(state.range(0));
  auto c = make_container<Container, Compare>(count);
  auto const& sorted = sorted_records<Compare>(count);
  std::mt19937_64 rng(1);
  std::vector<RecordPtr> targets(4096);
  for(auto& target : targets) {
    target = sorted[rng() % count];
  }

  std::size_t i = 0;
  for(auto const _ : state) {
    auto target = targets[i++ % targets.size()];
    auto it = find_record<Container, Compare>(c, target);
    if(*it != target) [[unlikely]] {
      state.SkipWithError("Found the wrong record");
      return;
    }
    benchmark::DoNotOptimize(it);
  }
}

// Same as bm_find but with std::lower_bound rather than the container's own
// search. Only sensible for random access iterators.
template <typename Container, typename Compare>
void bm_find_std(benchmark::State& state) {
  auto const count = static_cast<std::size_t>(state.range(0));
  auto c = make_container<Container, Compare>(count);
  auto const& sorted = sorted_records<Compare>(count);
  std::mt19937_64 rng(1);
  std::vector<RecordPtr> targets(4096);
  for(auto& target : targets) {
    target = sorted[rng() % count];
  }

  std::size_t i = 0;
  for(auto const _ : state) {
    RecordPtr target = targets[i++ % targets.size()];
    auto it = std::lower_bound(c.begin(), c.end(), target, Compare{});
    while(*it != target) {
      ++it;
    }
    benchmark::DoNotOptimize(it);
  }
}

// Ranges searched by the search benchmarks.
enum class SearchRange {
  // The whole container, as when finding a record.
  kFull,
  // A few thousand elements starting anywhere, as when searching part of an
  // ordinal such as the descendants of a directory.
  kSubrange,
  // Up to 16 elements, as at the end of a galloping search.
  kShort,
};

template <typename Container>
struct SearchQuery {
  Container::iterator first;
  Container::iterator last;
  RecordPtr value = nullptr;
};

// Queries are mostly for values within the range searched, with a quarter
// for records that aren't in the container. Iterators are computed up front
// so that only the search is timed.
template <typename Container, typename Compare>
std::vector<SearchQuery<Container>>
make_search_queries(Container& c, std::size_t count, SearchRange range) {
  auto const& sorted = sorted_records<Compare>(count);
  auto const absent = pool_records(count);
  std::mt19937_64 rng(8);
  std::vector<SearchQuery<Container>> queries(4096);
  for(auto& query : queries) {
    std::size_t length = count;
    if(range == SearchRange::kSubrange) {
      length = std::min<std::size_t>(count, 256 + rng() % (4096 - 256 + 1));
    }
    else if(range == SearchRange::kShort) {
      length = std::min<std::size_t>(count, 1 + rng() % 16);
    }
    std::size_t const first = rng() % (count - length + 1);
    if constexpr(ContainerOps<Container>::kIsSequence) {
      query.first = c.begin() + static_cast<std::ptrdiff_t>(first);
      query.last = query.first + static_cast<std::ptrdiff_t>(length);
    }
    else {
      // Only full ranges without random access.
      BOOST_ASSERT(range == SearchRange::kFull);
      query.first = c.begin();
      query.last = c.end();
    }
    query.value = rng() % 4 == 0 ? absent[rng() % absent.size()]
                                 : sorted[first + rng() % length];
  }
  return queries;
}

// Fragments a container's segments the way directory moves do, without
// changing the order of its elements: blocks are rotated away and back
// again. Only meaningful for segmented containers.
template <typename Container>
void fragment(Container& c, std::size_t moves, std::size_t block_size) {
  using Ops = ContainerOps<Container>;
  auto const count = static_cast<std::ptrdiff_t>(c.size());
  auto const block = static_cast<std::ptrdiff_t>(block_size);
  std::mt19937_64 rng(9);
  for(std::size_t i = 0; i < moves; ++i) {
    auto const first = static_cast<std::ptrdiff_t>(
        rng() % static_cast<std::size_t>(count - block));
    auto const target = static_cast<std::ptrdiff_t>(
        rng() % static_cast<std::size_t>(count + 1));
    if(target >= first && target <= first + block) {
      continue;
    }
    if(target > first) {
      // [first, first + block) moves to [target - block, target), then back.
      Ops::rotate(c, c.begin() + first, c.begin() + first + block, c.begin() + target);
      Ops::rotate(c, c.begin() + first, c.begin() + target - block, c.begin() + target);
    }
    else {
      // [first, first + block) moves to [target, target + block), then back.
      Ops::rotate(c, c.begin() + target, c.begin() + first, c.begin() + first + block);
      Ops::rotate(
          c,
          c.begin() + target,
          c.begin() + target + block,
          c.begin() + first + block);
    }
  }
}

// Directory moves used to fragment containers for the Fragmented search
// benchmarks.
constexpr std::size_t kFragmentMoves = 1000;
constexpr std::size_t kFragmentBlockSize = 1024;

// Just the search, with either the container's own lower_bound or
// upper_bound or the standard algorithm.
template <typename Container, typename Compare, bool Upper, bool Std>
void bm_search(benchmark::State& state, SearchRange range, bool fragmented) {
  using Ops = ContainerOps<Container>;
  auto const count = static_cast<std::size_t>(state.range(0));
  auto c = make_container<Container, Compare>(count);
  if constexpr(ContainerOps<Container>::kIsSequence) {
    if(fragmented) {
      fragment(c, kFragmentMoves, kFragmentBlockSize);
      if(!std::is_sorted(c.begin(), c.end(), Compare{})) {
        state.SkipWithError("Fragmenting changed the order of the container");
        return;
      }
    }
  }
  else {
    BOOST_ASSERT(!fragmented);
  }
  auto queries = make_search_queries<Container, Compare>(c, count, range);
  Compare compare;

  std::size_t i = 0;
  for(auto const _ : state) {
    auto const& query = queries[i++ % queries.size()];
    typename Container::iterator it;
    if constexpr(Std && Upper) {
      it = std::upper_bound(query.first, query.last, query.value, compare);
    }
    else if constexpr(Std) {
      it = std::lower_bound(query.first, query.last, query.value, compare);
    }
    else if constexpr(Upper) {
      it = Ops::upper_bound(c, query.first, query.last, query.value, compare);
    }
    else {
      it = Ops::lower_bound(c, query.first, query.last, query.value, compare);
    }
    benchmark::DoNotOptimize(it);
  }
}

// Live churn: each iteration adds a new record (GenericOrdinal::add) and
// removes a random existing one (GenericOrdinal::remove), keeping the size
// steady.
template <typename Container, typename Compare>
void add_remove_once(
    Container& c,
    std::vector<RecordPtr>& present,
    std::vector<RecordPtr>& absent,
    std::mt19937_64& rng) {
  using Ops = ContainerOps<Container>;
  auto& incoming = absent[rng() % absent.size()];
  auto& outgoing = present[rng() % present.size()];

  Ops::insert(c, insertion_point<Container, Compare>(c, incoming), incoming);
  Ops::erase(c, find_record<Container, Compare>(c, outgoing));
  std::swap(incoming, outgoing);
}

template <typename Container, typename Compare>
void bm_add_remove(benchmark::State& state) {
  auto const count = static_cast<std::size_t>(state.range(0));
  auto c = make_container<Container, Compare>(count);
  std::vector<RecordPtr> present = sorted_records<Compare>(count);
  std::vector<RecordPtr> absent = pool_records(count);
  std::mt19937_64 rng(2);

  for(auto _ : state) {
    add_remove_once<Container, Compare>(c, present, absent, rng);
  }

  verify<Container, Compare>(state, c, count);
}

// Restores the sizes of records modified during a benchmark so that cached
// sorted lists stay valid.
class SizeRestorer {
 public:
  void change(RecordPtr rec, std::uint64_t size) {
    saved_.emplace_back(rec, rec->size);
    rec->size = size;
  }

  ~SizeRestorer() {
    for(auto const& it : std::views::reverse(saved_)) {
      it.first->size = it.second;
    }
  }

 private:
  std::vector<std::pair<RecordPtr, std::uint64_t>> saved_;
};

// A file changes size and its entry in the size ordinal is moved to the new
// position. This is the original GenericOrdinal::handle_record_changed
// algorithm, which shifts every element between the old and new position.
template <typename Container, typename Compare>
void bm_update_shift(benchmark::State& state) {
  using Ops = ContainerOps<Container>;
  auto const count = static_cast<std::size_t>(state.range(0));
  auto c = make_container<Container, Compare>(count);
  auto const& sorted = sorted_records<Compare>(count);
  auto const& all_records = unsorted_records(count + kPoolSize);
  SizeRestorer restorer;
  std::mt19937_64 rng(3);
  Compare compare;

  for(auto const _ : state) {
    RecordPtr rec = sorted[rng() % count];
    auto const old_location = find_record<Container, Compare>(c, rec);
    // Borrow a realistic size from another record.
    restorer.change(rec, all_records[rng() % all_records.size()]->size);

    auto new_location = Ops::lower_bound(c, c.begin(), old_location, rec, compare);
    if(old_location == new_location) {
      new_location = Ops::lower_bound(c, std::next(old_location), c.end(), rec, compare);
    }

    if(old_location < new_location) {
      auto saved = std::move(*old_location);
      std::move(std::next(old_location), new_location, old_location);
      *std::prev(new_location) = std::move(saved);
    }
    else if(new_location < old_location) {
      auto saved = std::move(*old_location);
      std::move_backward(new_location, old_location, std::next(old_location));
      *new_location = std::move(saved);
    }
  }

  verify<Container, Compare>(state, c, count);
}

// Same as bm_update_shift but repositions with an erase followed by an
// insert, as GenericOrdinal::handle_record_changed now does.
template <typename Container, typename Compare>
void bm_update_erase_insert(benchmark::State& state) {
  using Ops = ContainerOps<Container>;
  auto const count = static_cast<std::size_t>(state.range(0));
  auto c = make_container<Container, Compare>(count);
  auto const& sorted = sorted_records<Compare>(count);
  auto const& all_records = unsorted_records(count + kPoolSize);
  SizeRestorer restorer;
  std::mt19937_64 rng(3);

  for(auto _ : state) {
    RecordPtr rec = sorted[rng() % count];
    Ops::erase(c, find_record<Container, Compare>(c, rec));
    restorer.change(rec, all_records[rng() % all_records.size()]->size);
    Ops::insert(c, insertion_point<Container, Compare>(c, rec), rec);
  }

  verify<Container, Compare>(state, c, count);
}

// Bulk adds as in GenericOrdinal::resolve: a sorted batch of new records is
// added to the ordinal. Each iteration starts from a fresh copy of the
// ordinal, which isn't timed.
template <typename Container, typename Compare, typename AddBatch>
void bm_bulk_add(benchmark::State& state, AddBatch add_batch) {
  auto const count = static_cast<std::size_t>(state.range(0));
  auto const batch_size = static_cast<std::size_t>(state.range(1));
  auto const& sorted = sorted_records<Compare>(count);
  auto batch = pool_records(count);
  batch.resize(batch_size);
  std::sort(batch.begin(), batch.end(), Compare{});

  auto const final_count = static_cast<double>(count + batch_size);

  for(auto const _ : state) {
    state.PauseTiming();
    MemoryScope const build_scope;
    Container c;
    ContainerOps<Container>::assign(c, sorted.begin(), sorted.end());
    auto const container_bytes = build_scope.net_bytes();
    MemoryScope const add_scope;
    state.ResumeTiming();

    add_batch(c, batch);
    benchmark::DoNotOptimize(c);

    state.PauseTiming();
    // Memory used by the container, before and after the add, relative to the
    // final number of records.
    auto const per_record = [&](std::ptrdiff_t bytes) {
      return static_cast<double>(bytes) / final_count;
    };
    state.counters["bytes_per_record"] = per_record(
        container_bytes + add_scope.net_bytes());
    state.counters["peak_bytes_per_record"] = per_record(
        container_bytes + add_scope.peak_bytes());
    bool ok = verify<Container, Compare>(state, c, count + batch_size);
    state.ResumeTiming();
    if(!ok) {
      break;
    }
  }
}

// The original resolve: append the batch and merge it in.
template <typename Container, typename Compare>
void bm_bulk_inplace_merge(benchmark::State& state) {
  bm_bulk_add<Container, Compare>(
      state,
      [](Container& c, std::vector<RecordPtr> const& batch) {
        auto const bookmark = c.size();
        for(RecordPtr rec : batch) {
          c.push_back(rec);
        }
        auto middle = c.begin();
        std::advance(middle, bookmark);
        std::inplace_merge(c.begin(), middle, c.end(), Compare{});
      });
}

// Insert each record individually. Because the batch is sorted, each search
// starts just after the previous insertion.
template <typename Container, typename Compare>
void bm_bulk_insert(benchmark::State& state) {
  using Ops = ContainerOps<Container>;
  bm_bulk_add<Container, Compare>(
      state,
      [](Container& c, std::vector<RecordPtr> const& batch) {
        auto pos = c.begin();
        for(RecordPtr rec : batch) {
          pos = Ops::upper_bound(c, pos, c.end(), rec, Compare{});
          pos = std::next(Ops::insert(c, pos, rec));
        }
      });
}

// Build a new container in one pass, binary searching for where each new
// record goes and copying the existing records in between.
template <typename Container, typename Compare>
void bm_bulk_rebuild(benchmark::State& state) {
  using Ops = ContainerOps<Container>;
  bm_bulk_add<Container, Compare>(
      state,
      [](Container& c, std::vector<RecordPtr> const& batch) {
        Container merged;
        auto it = c.begin();
        for(RecordPtr rec : batch) {
          auto pos = Ops::upper_bound(c, it, c.end(), rec, Compare{});
          for(; it != pos; ++it) {
            merged.push_back(*it);
          }
          merged.push_back(rec);
        }
        for(; it != c.end(); ++it) {
          merged.push_back(*it);
        }
        c = std::move(merged);
      });
}

// Advances an iterator by n, which must not pass the end. Cheap for random
// access iterators and SegmentedSequence, which can skip within a segment.
template <typename Iterator>
Iterator jump(Iterator it, std::size_t n) {
  using category = std::iterator_traits<Iterator>::iterator_category;
  if constexpr(std::is_base_of_v<std::random_access_iterator_tag, category>) {
    return it + static_cast<std::ptrdiff_t>(n);
  }
  else {
    it.advance(static_cast<std::ptrdiff_t>(n));
    return it;
  }
}

// upper_bound in [first, c.end()) for a value expected to be near first,
// where remaining is the number of elements in that range. Probes 1, 2, 4, ...
// elements ahead until passing the value, then binary searches the last step.
// About 2 * log2(distance to the result) comparisons.
template <typename Container, typename Compare>
Container::iterator gallop_upper_bound(
    Container& c,
    typename Container::iterator first,
    std::size_t remaining,
    RecordPtr value,
    Compare compare) {
  auto lo = first;
  std::size_t step = 1;
  while(step <= remaining) {
    auto const probe = jump(lo, step - 1);
    if(compare(value, *probe)) {
      return ContainerOps<Container>::upper_bound(c, lo, probe, value, compare);
    }
    lo = std::next(probe);
    remaining -= step;
    step *= 2;
  }
  return ContainerOps<Container>::upper_bound(c, lo, c.end(), value, compare);
}

// Same as bm_bulk_rebuild, but galloping from the previous insertion point
// instead of binary searching the rest of the container.
template <typename Container, typename Compare>
void bm_bulk_gallop(benchmark::State& state) {
  bm_bulk_add<Container, Compare>(
      state,
      [](Container& c, std::vector<RecordPtr> const& batch) {
        Container merged;
        auto it = c.begin();
        std::size_t remaining = c.size();
        for(RecordPtr rec : batch) {
          auto pos = gallop_upper_bound(c, it, remaining, rec, Compare{});
          for(; it != pos; ++it, --remaining) {
            merged.push_back(*it);
          }
          merged.push_back(rec);
        }
        for(; it != c.end(); ++it) {
          merged.push_back(*it);
        }
        c = std::move(merged);
      });
}

// Moves the block of block_size records starting at block_begin so that it
// sits immediately before target, as in PathOrdinal::handle_records_changed.
// The moved records are given new keys from the gap below target.
template <typename Container>
void move_block(
    Container& c,
    typename Container::iterator block_begin,
    typename Container::iterator block_end,
    typename Container::iterator target,
    std::size_t block_size) {
  RecordPtr target_rec = *target;
  bool const moving_down = target_rec->key < (*block_begin)->key;
  double const high = target_rec->key;
  double const low = target == c.begin() ? high - 1 : (*std::prev(target))->key;
  double const step = (high - low) / static_cast<double>(block_size + 1);
  double key = low;

  if constexpr(!ContainerOps<Container>::kIsSequence) {
    // A set's elements can't change key in place, so take the block out,
    // renumber it and put it back.
    std::vector<RecordPtr> block(block_begin, block_end);
    c.erase(block_begin, block_end);
    for(RecordPtr rec : block) {
      key += step;
      rec->key = key;
    }
    c.insert(block.begin(), block.end());
    (void)moving_down;
  }
  else {
    for(auto it = block_begin; it != block_end; ++it) {
      key += step;
      (*it)->key = key;
    }

    if(moving_down) {
      ContainerOps<Container>::rotate(c, target, block_begin, block_end);
    }
    else {
      ContainerOps<Container>::rotate(c, block_begin, block_end, target);
    }
  }
}

void reset_keys(std::vector<RecordPtr> const& by_index) {
  for(std::size_t i = 0; i < by_index.size(); ++i) {
    by_index[i]->key = static_cast<double>(i);
  }
}

// Directory move in the path ordinal: a contiguous block of records (the
// directory and its descendants) is moved to a new position. The block is
// moved away and then back again, which keeps the keys from losing precision
// as gaps are repeatedly subdivided, so this is two moves. Moving a block
// also walks it to renumber the keys, which is O(block) for every container.
//
// Requires that the container is sorted by key and that by_index[i] has key
// i, which is restored afterwards. original_keys must hold block_size keys.
template <typename Container>
void move_block_away_and_back(
    Container& c,
    std::vector<RecordPtr> const& by_index,
    std::size_t block_size,
    std::vector<double>& original_keys,
    std::mt19937_64& rng) {
  using Ops = ContainerOps<Container>;
  CompareKey const compare;
  auto const count = by_index.size();

  // The record at index i is always at position i. Pick a block that doesn't
  // reach the end and a target outside of it.
  std::size_t const first = rng() % (count - block_size);
  std::size_t target_index = rng() % (count - block_size - 1);
  if(target_index >= first) {
    target_index += block_size + 1;
  }
  RecordPtr first_rec = by_index[first];
  RecordPtr target_rec = by_index[target_index];

  auto block_begin = Ops::lower_bound(c, c.begin(), c.end(), first_rec, compare);
  auto block_end =
      Ops::lower_bound(c, block_begin, c.end(), by_index[first + block_size], compare);
  RecordPtr after_rec = *block_end;
  auto saved_key = original_keys.begin();
  for(auto it = block_begin; it != block_end; ++it) {
    *saved_key++ = (*it)->key;
  }

  // Move away.
  auto target = Ops::lower_bound(c, c.begin(), c.end(), target_rec, compare);
  move_block(c, block_begin, block_end, target, block_size);

  // Move back. Find everything while the container is still sorted by the
  // temporary keys.
  block_begin = Ops::lower_bound(c, c.begin(), c.end(), first_rec, compare);
  block_end = std::next(block_begin, block_size);
  target = Ops::lower_bound(c, c.begin(), c.end(), after_rec, compare);
  move_block(c, block_begin, block_end, target, block_size);

  // Put the original keys back. They're consistent with the original
  // position, which the block is now back in.
  saved_key = original_keys.begin();
  for(auto it = Ops::lower_bound(c, c.begin(), c.end(), first_rec, compare);
      saved_key != original_keys.end();
      ++it) {
    (*it)->key = *saved_key++;
  }
}

template <typename Container>
void bm_move_block(benchmark::State& state) {
  auto const count = static_cast<std::size_t>(state.range(0));
  auto const block_size = static_cast<std::size_t>(state.range(1));
  if(block_size + 1 >= count) {
    state.SkipWithError("Block is too large for the container");
    return;
  }

  auto const& by_index = unsorted_records(count);
  // Keys are rewritten below, reset them so each run starts sorted.
  reset_keys(by_index);
  auto c = make_container<Container, CompareKey>(count);
  std::mt19937_64 rng(4);
  std::vector<double> original_keys(block_size);

  for(auto _ : state) {
    move_block_away_and_back(c, by_index, block_size, original_keys, rng);
  }

  verify<Container, CompareKey>(state, c, count);
  reset_keys(by_index);
}

// Reports the layout of a segmented container: the number of segments, the
// smallest segment other than the last, and the fraction of those below the
// merge threshold.
template <typename Container>
void report_segments(benchmark::State& state, Container const& c, std::string const& prefix) {
  if constexpr(requires { c.segment_sizes(); }) {
    auto sizes = c.segment_sizes();
    state.counters[prefix + "_segments"] = static_cast<double>(sizes.size());
    if(sizes.size() > 1) {
      sizes.pop_back();
      std::size_t small = 0;
      for(auto size : sizes) {
        small += size < static_cast<std::size_t>(Container::kMergeThreshold);
      }
      state.counters[prefix + "_min_segment"] = static_cast<double>(
          *std::min_element(sizes.begin(), sizes.end()));
      state.counters[prefix + "_small_segments"] = static_cast<double>(small) /
                                                   static_cast<double>(
                                                       sizes.size());
    }
  }
}

// Memory used per record by each container after being built, after live
// churn, and after directory moves. Runs a fixed amount of work once, the
// reported time isn't meaningful.
template <template <typename> class ContainerFor>
void bm_memory(benchmark::State& state) {
  auto const count = static_cast<std::size_t>(state.range(0));
  auto const per_record = [count](std::ptrdiff_t bytes) {
    return static_cast<double>(bytes) / static_cast<double>(count);
  };

  // Counters are set at the end because adding them allocates.
  double build = 0;
  double build_peak = 0;
  double churn = 0;
  double moves = 0;

  for(auto const _ : state) {
    {
      // Set up everything other than the container before measuring.
      std::vector<RecordPtr> present = sorted_records<CompareSize>(count);
      std::vector<RecordPtr> absent = pool_records(count);
      std::mt19937_64 rng(5);

      using Container = ContainerFor<CompareSize>;
      MemoryScope const scope;
      auto c = make_container<Container, CompareSize>(count);
      build = per_record(scope.net_bytes());
      build_peak = per_record(scope.peak_bytes());

      for(std::size_t i = 0; i < kMemoryChurnOperations; ++i) {
        add_remove_once<Container, CompareSize>(c, present, absent, rng);
      }
      churn = per_record(scope.net_bytes());

      if(!verify<Container, CompareSize>(state, c, count)) {
        return;
      }
      report_segments(state, c, "churn");
    }

    {
      auto const& by_index = unsorted_records(count);
      reset_keys(by_index);
      sorted_records<CompareKey>(count);
      std::vector<double> original_keys(kMemoryMoveBlockSize);
      std::mt19937_64 rng(6);

      using Container = ContainerFor<CompareKey>;
      MemoryScope const scope;
      auto c = make_container<Container, CompareKey>(count);
      for(std::size_t i = 0; i < kMemoryMoveOperations; ++i) {
        move_block_away_and_back(c, by_index, kMemoryMoveBlockSize, original_keys, rng);
      }
      moves = per_record(scope.net_bytes());
      report_segments(state, c, "moves");

      bool ok = verify<Container, CompareKey>(state, c, count);
      reset_keys(by_index);
      if(!ok) {
        return;
      }
    }
  }

  state.counters["build"] = build;
  state.counters["build_peak"] = build_peak;
  state.counters["churn"] = churn;
  state.counters["moves"] = moves;
}

// -----------------------------------------------------------------------------
// Registration

template <typename Fn>
benchmark::Benchmark* register_benchmark(
    char const* operation,
    char const* ordering,
    std::string const& container_label,
    Fn fn) {
  auto* bm = benchmark::RegisterBenchmark(
      std::string(operation) + "/" + ordering + "/" + container_label,
      fn);
  bm->Unit(benchmark::kMicrosecond);
  return bm;
}

template <typename Fn>
void register_sized(
    char const* operation,
    char const* ordering,
    std::string const& container_label,
    Fn fn) {
  auto* bm = register_benchmark(operation, ordering, container_label, fn);
  for(auto count : kRecordCounts) {
    bm->Arg(count);
  }
}

template <typename Container, typename Compare>
void register_sequence_ordering(std::string const& label);

template <typename Container, typename Compare>
void register_ordering(std::string const& label) {
  using Ops = ContainerOps<Container>;
  register_sized("Build", Compare::kLabel, label, bm_build<Container, Compare>);
  register_sized("Iterate", Compare::kLabel, label, bm_iterate<Container, Compare>);
  register_sized("Find", Compare::kLabel, label, bm_find<Container, Compare>);
  register_sized("AddRemove", Compare::kLabel, label, bm_add_remove<Container, Compare>);

  auto const register_bulk = [&](char const* operation, auto fn) {
    auto* bm = register_benchmark(operation, Compare::kLabel, label, fn);
    for(auto count : kRecordCounts) {
      for(auto batch : kBulkAddCounts) {
        bm->Args({count, batch});
      }
    }
    bm->ArgNames({"records", "batch"});
  };
  register_bulk("BulkInsert", bm_bulk_insert<Container, Compare>);

  if constexpr(!Ops::kIsSequence) {
    // Only full range searches, there's no positional access to pick a
    // subrange.
    register_sized("LowerBoundFull", Compare::kLabel, label, [](benchmark::State& state) {
      bm_search<Container, Compare, false, false>(state, SearchRange::kFull, false);
    });
    register_sized("UpperBoundFull", Compare::kLabel, label, [](benchmark::State& state) {
      bm_search<Container, Compare, true, false>(state, SearchRange::kFull, false);
    });
  }
  else {
    register_sequence_ordering<Container, Compare>(label);
  }
}

// Benchmarks that need positional access.
template <typename Container, typename Compare>
void register_sequence_ordering(std::string const& label) {
  register_sized("FindStd", Compare::kLabel, label, bm_find_std<Container, Compare>);
  register_sized(
      "RandomIndex",
      Compare::kLabel,
      label,
      bm_random_access<Container, Compare, true>);
  register_sized(
      "RandomOffset",
      Compare::kLabel,
      label,
      bm_random_access<Container, Compare, false>);

  // Named <bound><range>[Std][Fragmented], e.g. UpperBoundShortStd.
  auto const register_search =
      [&](std::string const& operation, auto fn, SearchRange range) {
        register_sized(
            operation.c_str(),
            Compare::kLabel,
            label,
            [fn, range](benchmark::State& state) { fn(state, range, false); });
        if constexpr(ContainerOps<Container>::kHasOwnSearch) {
          // Fragmenting with rotate is O(n) per move for contiguous containers.
          register_sized(
              (operation + "Fragmented").c_str(),
              Compare::kLabel,
              label,
              [fn, range](benchmark::State& state) { fn(state, range, true); });
        }
      };
  for(auto [range, range_label] :
      {std::pair{SearchRange::kFull, "Full"},
       std::pair{SearchRange::kSubrange, "Subrange"},
       std::pair{SearchRange::kShort, "Short"}}) {
    register_search(
        std::string("LowerBound") + range_label + "Std",
        bm_search<Container, Compare, false, true>,
        range);
    register_search(
        std::string("UpperBound") + range_label + "Std",
        bm_search<Container, Compare, true, true>,
        range);
    if constexpr(ContainerOps<Container>::kHasOwnSearch) {
      register_search(
          std::string("LowerBound") + range_label,
          bm_search<Container, Compare, false, false>,
          range);
      register_search(
          std::string("UpperBound") + range_label,
          bm_search<Container, Compare, true, false>,
          range);
    }
  }

  auto const register_bulk = [&](char const* operation, auto fn) {
    auto* bm = register_benchmark(operation, Compare::kLabel, label, fn);
    for(auto count : kRecordCounts) {
      for(auto batch : kBulkAddCounts) {
        bm->Args({count, batch});
      }
    }
    bm->ArgNames({"records", "batch"});
  };
  register_bulk("BulkInplaceMerge", bm_bulk_inplace_merge<Container, Compare>);
  register_bulk("BulkRebuild", bm_bulk_rebuild<Container, Compare>);
  register_bulk("BulkGallop", bm_bulk_gallop<Container, Compare>);
}

template <template <typename> class ContainerFor>
void register_container(std::string const& label) {
  register_ordering<ContainerFor<CompareName>, CompareName>(label);
  register_ordering<ContainerFor<CompareSize>, CompareSize>(label);

  // The operations that look up a record, with ties ordered by address.
  auto const register_tied = [&]<typename Compare> {
    using Container = ContainerFor<Compare>;
    register_sized("Find", Compare::kLabel, label, bm_find<Container, Compare>);
    register_sized("AddRemove", Compare::kLabel, label, bm_add_remove<Container, Compare>);
    register_sized(
        "UpdateEraseInsert",
        Compare::kLabel,
        label,
        bm_update_erase_insert<Container, Compare>);
  };
  register_tied.template operator()<CompareNameTied>();
  register_tied.template operator()<CompareSizeTied>();
  register_tied.template operator()<CompareNameTiedC>();
  register_tied.template operator()<CompareSizeTiedC>();

  using SizeContainer = ContainerFor<CompareSize>;
  if constexpr(ContainerOps<SizeContainer>::kIsSequence) {
    register_sized(
        "UpdateShift",
        CompareSize::kLabel,
        label,
        bm_update_shift<SizeContainer, CompareSize>);
  }
  register_sized(
      "UpdateEraseInsert",
      CompareSize::kLabel,
      label,
      bm_update_erase_insert<SizeContainer, CompareSize>);

  auto* move = register_benchmark(
      "MoveBlock",
      CompareKey::kLabel,
      label,
      bm_move_block<ContainerFor<CompareKey>>);
  for(auto count : kRecordCounts) {
    for(std::int64_t block : {16, 1024, 64 * 1024}) {
      move->Args({count, block});
    }
  }
  move->ArgNames({"records", "block"});

  auto* memory = benchmark::RegisterBenchmark(
      "Memory/" + label,
      bm_memory<ContainerFor>);
  for(auto count : kRecordCounts) {
    memory->Arg(count);
  }
  memory->Iterations(1)->Unit(benchmark::kMillisecond);
}

// Building an ordinal sorts records that are in address order, as they are
// when copied out of a table. Compares sorting with the ordering's own
// comparator, with a stable sort that keeps ties in address order, and with a
// comparator that orders ties by address, which all end up with the same
// order of ties when the stable sort is used.
enum class SortKind {
  kStd,
  kStable,
  kRangesStable,
  kTieBroken,
  kRangesSort,
  kRangesTieBroken
};

template <typename Compare, typename Tied, SortKind Kind>
void bm_sort(benchmark::State& state) {
  auto const count = static_cast<std::size_t>(state.range(0));
  std::vector<RecordPtr> input = unsorted_records(count);
  // NOLINTNEXTLINE(bugprone-nondeterministic-pointer-iteration-order)
  std::ranges::sort(input, std::less<RecordPtr>{});
  std::vector<RecordPtr> work;
  for(auto const _ : state) {
    state.PauseTiming();
    work = input;
    state.ResumeTiming();
    if constexpr(Kind == SortKind::kStd) {
      std::sort(work.begin(), work.end(), Compare{});
    }
    else if constexpr(Kind == SortKind::kStable) {
      std::stable_sort(work.begin(), work.end(), Compare{});
    }
    else if constexpr(Kind == SortKind::kRangesStable) {
      std::ranges::stable_sort(work, Compare{});
    }
    else if constexpr(Kind == SortKind::kRangesSort) {
      std::ranges::sort(work, Compare{});
    }
    else if constexpr(Kind == SortKind::kRangesTieBroken) {
      std::ranges::sort(work, Tied{});
    }
    else {
      std::sort(work.begin(), work.end(), Tied{});
    }
    benchmark::DoNotOptimize(work.data());
  }
  if constexpr(Kind != SortKind::kStd && Kind != SortKind::kRangesSort) {
    if(!std::is_sorted(work.begin(), work.end(), Tied{})) {
      state.SkipWithError("Ties are not in address order");
    }
  }
}

// Not a timing: reports how many records tie with their neighbours under each
// ordering, which sets how much a linear scan for a record among its
// equivalents costs. mean_scan is the average number of records passed
// before reaching a random record, starting at the first equivalent one.
template <typename Compare>
void bm_tie_stats(benchmark::State& state) {
  auto const count = static_cast<std::size_t>(state.range(0));
  auto const& sorted = sorted_records<Compare>(count);
  Compare compare;
  double mean_scan = 0;
  std::size_t longest = 0;
  std::size_t runs = 0;
  for(auto const _ : state) {
    double scan_total = 0;
    std::size_t start = 0;
    runs = 0;
    longest = 0;
    while(start < sorted.size()) {
      std::size_t end = start + 1;
      while(end < sorted.size() && !compare(sorted[start], sorted[end])) {
        ++end;
      }
      auto const length = end - start;
      scan_total += static_cast<double>(length) *
                    static_cast<double>(length - 1) / 2;
      longest = std::max(longest, length);
      ++runs;
      start = end;
    }
    mean_scan = scan_total / static_cast<double>(sorted.size());
  }
  state.counters["mean_scan"] = mean_scan;
  state.counters["longest_run"] = static_cast<double>(longest);
  state.counters["runs"] = static_cast<double>(runs);
}

} // namespace

int main(int argc, char** argv) {
  auto const register_sort = [&]<typename Compare, typename Tied> {
    for(auto const count : kRecordCounts) {
      auto const name = [&](char const* kind) {
        return std::string("Sort/") + Compare::kLabel + "/" + kind;
      };
      benchmark::RegisterBenchmark(name("std"), bm_sort<Compare, Tied, SortKind::kStd>)
          ->Arg(count)
          ->Unit(benchmark::kMillisecond);
      benchmark::RegisterBenchmark(
          name("stable"),
          bm_sort<Compare, Tied, SortKind::kStable>)
          ->Arg(count)
          ->Unit(benchmark::kMillisecond);
      benchmark::RegisterBenchmark(
          name("ranges_stable"),
          bm_sort<Compare, Tied, SortKind::kRangesStable>)
          ->Arg(count)
          ->Unit(benchmark::kMillisecond);
      benchmark::RegisterBenchmark(
          name("ranges_sort"),
          bm_sort<Compare, Tied, SortKind::kRangesSort>)
          ->Arg(count)
          ->Unit(benchmark::kMillisecond);
      benchmark::RegisterBenchmark(
          name("ranges_tiebroken"),
          bm_sort<Compare, Tied, SortKind::kRangesTieBroken>)
          ->Arg(count)
          ->Unit(benchmark::kMillisecond);
      benchmark::RegisterBenchmark(
          name("tiebroken"),
          bm_sort<Compare, Tied, SortKind::kTieBroken>)
          ->Arg(count)
          ->Unit(benchmark::kMillisecond);
    }
  };
  register_sort.template operator()<CompareName, CompareNameTied>();
  register_sort.template operator()<CompareSize, CompareSizeTied>();
  for(auto const count : kRecordCounts) {
    benchmark::RegisterBenchmark("TieStats/name", bm_tie_stats<CompareName>)
        ->Arg(count)
        ->Iterations(1);
    benchmark::RegisterBenchmark("TieStats/size", bm_tie_stats<CompareSize>)
        ->Arg(count)
        ->Iterations(1);
  }
  register_container<VectorFor>("vector");
  // register_container<DequeFor>("deque");
  // The default segment size, and others for comparison.
  register_container<SegmentedSequenceFor>("SegmentedSequence");
  register_container<TieredSequenceFor>("TieredSequence");
  register_container<TieredSequenceSized<2048>::For>("TieredSequence_2048");
  register_container<TieredSequenceSized<4096>::For>("TieredSequence_4096");
  register_container<TieredSequenceSized<8192>::For>("TieredSequence_8192");
  register_container<TieredSequenceSized<16384>::For>("TieredSequence_16384");
  // register_container<SegmentedSequenceSized<1 *
  // 1024>::For>("SegmentedSequence1K");
  // register_container<SegmentedSequenceSized<4
  // * 1024>::For>("SegmentedSequence4K");
  // register_container<SegmentedSequenceSized<16
  // * 1024>::For>("SegmentedSequence16K");
  // register_container<BtreeFor>("btree");

  benchmark::Initialize(&argc, argv);
  if(benchmark::ReportUnrecognizedArguments(argc, argv)) {
    return 1;
  }
  benchmark::RunSpecifiedBenchmarks();
  benchmark::Shutdown();
  return 0;
}
