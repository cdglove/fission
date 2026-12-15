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
#include "fission/ui/Formatting.hpp"

#include <algorithm>
#include <charconv>
#include <ctime>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>

namespace fission::ui {

namespace {

std::locale const& UserLocale() {
  static std::locale const loc = [] {
    try {
      return std::locale("");
    }
    catch(...) {
      return std::locale::classic();
    }
  }();
  return loc;
}

struct GroupingInfo {
  char sep = ',';
  std::string grouping;
};

GroupingInfo const& UserGrouping() {
  static GroupingInfo const info = [] {
    GroupingInfo g;
    auto const& facet = std::use_facet<std::numpunct<char>>(UserLocale());
    g.sep = facet.thousands_sep();
    g.grouping = facet.grouping();
    return g;
  }();
  return info;
}

} // namespace

std::string FormatCount(std::uint64_t n) {
  char digits[32];
  auto [ptr, ec] = std::to_chars(digits, digits + sizeof(digits), n);
  std::string_view const raw(digits, static_cast<std::size_t>(ptr - digits));

  GroupingInfo const& g = UserGrouping();
  if(g.grouping.empty() || g.grouping[0] <= 0 || raw.size() <= 1) {
    return std::string(raw);
  }

  std::string out;
  out.reserve(raw.size() + raw.size() / 3);
  std::size_t group_idx = 0;
  std::size_t group_count = 0;
  std::size_t group_size = static_cast<std::size_t>(g.grouping[0]);
  for(std::size_t i = raw.size(); i > 0; --i) {
    if(group_count == group_size) {
      out.push_back(g.sep);
      group_count = 0;
      if(group_idx + 1 < g.grouping.size() && g.grouping[group_idx + 1] > 0) {
        ++group_idx;
        group_size = static_cast<std::size_t>(g.grouping[group_idx]);
      }
    }
    out.push_back(raw[i - 1]);
    ++group_count;
  }
  std::reverse(out.begin(), out.end());
  return out;
}

std::string FormatFractionPlatform(double value, int precision) {
  std::ostringstream oss;
  oss.imbue(UserLocale());
  oss << std::fixed << std::setprecision(precision) << value;
  return oss.str();
}

std::string FormatTime(std::time_t t) {
  std::tm local_tm = {};
  if(!localtime_r(&t, &local_tm)) {
    return {};
  }
  char buf[128] = {};
  std::size_t const n = std::strftime(buf, sizeof(buf), "%x %X", &local_tm);
  return std::string(buf, n);
}

} // namespace fission::ui
