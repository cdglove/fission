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

#ifndef FISSIONDAEMON_EVENTPAGE_HPP_
#define FISSIONDAEMON_EVENTPAGE_HPP_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace fission_daemon {

// Collects the events after since that fit in one response, from a replay of
// the change history. The replay doesn't deliver events in order of id: on
// macOS the first events can have ids near the end of the history, and the
// rest arrive in segments that are each out of order. So the page can't stop
// at the first event that doesn't fit. Instead, once the events take twice
// page_bytes, the ones with the highest ids are left out until the rest fit
// in page_bytes, and events after the last one kept are ignored from then
// on. Every event up to last_id() is collected, so the next request starts
// after it.
class EventPage {
 public:
  struct Event {
    std::string path;
    std::uint32_t flags = 0;
    std::uint64_t id = 0;
  };

  // What a change takes in a response besides its path, rounded up.
  static constexpr std::size_t kOverheadBytes = 64;

  // An event with any of pair_flags may be the first half of a pair with the
  // event with the next id, such as the two halves of a rename. Pairs aren't
  // split between pages.
  EventPage(std::uint64_t since, std::size_t page_bytes, std::uint32_t pair_flags)
      : since_(since)
      , page_bytes_(page_bytes)
      , pair_flags_(pair_flags) {
  }

  // Whether an event with this id is left for the next request.
  bool after_page(std::uint64_t id) const {
    return id > last_id_;
  }

  // Ignores events up to since, and those after the page.
  void add(Event event) {
    if(event.id <= since_ || after_page(event.id)) {
      return;
    }
    bytes_ += cost(event);
    events_.push_back(std::move(event));
    if(bytes_ > 2 * page_bytes_) {
      trim();
    }
  }

  // The events, in order of id, leaving out those that don't fit.
  std::vector<Event> take() {
    if(bytes_ > page_bytes_) {
      trim();
    }
    else {
      sort();
    }
    bytes_ = 0;
    return std::move(events_);
  }

  // Whether events were left out, to be asked for in the next request.
  bool full() const {
    return last_id_ != kNoLimit;
  }

  // When full, every event after since and up to this has been collected.
  std::uint64_t last_id() const {
    return last_id_;
  }

 private:
  static constexpr std::uint64_t kNoLimit = std::numeric_limits<std::uint64_t>::max();

  static std::size_t cost(Event const& event) {
    return event.path.size() + kOverheadBytes;
  }

  void sort() {
    std::ranges::stable_sort(events_, {}, &Event::id);
  }

  void trim() {
    sort();
    // At least one event is kept, so each page moves on.
    std::size_t bytes = 0;
    auto keep = events_.begin();
    while(keep != events_.end() &&
          (keep == events_.begin() || bytes + cost(*keep) <= page_bytes_)) {
      bytes += cost(*keep);
      ++keep;
    }
    auto const& last = *std::prev(keep);
    // The other half of a pair is taken whenever it arrives.
    last_id_ = (last.flags & pair_flags_) ? last.id + 1 : last.id;
    // Including any already collected with the same id or the other half.
    while(keep != events_.end() && keep->id <= last_id_) {
      bytes += cost(*keep);
      ++keep;
    }
    events_.erase(keep, events_.end());
    bytes_ = bytes;
  }

  std::uint64_t since_;
  std::size_t page_bytes_;
  std::uint32_t pair_flags_;
  std::uint64_t last_id_ = kNoLimit;
  std::vector<Event> events_;
  std::size_t bytes_ = 0;
};

} // namespace fission_daemon

#endif // FISSIONDAEMON_EVENTPAGE_HPP_
