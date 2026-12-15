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
#ifndef FSDB_SRC_COLLECTSPATH_HPP
#define FSDB_SRC_COLLECTSPATH_HPP
#pragma once

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "fsdb/Path.hpp"

#ifdef _WIN32
#  include <boost/nowide/convert.hpp>
#endif

namespace fsdb::detail {

inline PathView without_trailing_separators(PathView path) {
  while(path.string_view().size() > path.root_path().string_view().size() &&
        PathView::is_separator(path.string_view().back())) {
    path.remove_trailing_separator();
  }
  return path;
}

// The directories a scan leaves out, for asking about each directory as the
// scan reaches it. A directory is asked about before it's descended into, so
// matching the directory itself is enough to leave out everything in it.
//
// Most directories aren't excluded, so a scan first asks may_exclude with the
// directory's name, which it has already, and only builds the directory's
// path for contains if that says it might be. The names are only those of
// the excluded directories, usually one or two, so may_exclude is a length
// comparison for nearly every directory, with nothing allocated.
//
// Paths are compared as strings in the same form, except that on Windows both
// separators are the same, and so are upper and lower case ASCII letters, as
// paths that come from elsewhere, such as the registry, may differ in case
// from what's on disk.
class Exclusions {
 public:
  Exclusions() = default;
  explicit Exclusions(std::span<Path const> excluded) {
    paths_.reserve(excluded.size());
    for(Path const& path : excluded) {
      paths_.push_back(
          normalise(without_trailing_separators(PathView(path)).string_view()));
    }
    std::ranges::sort(paths_);
    paths_.erase(std::ranges::unique(paths_).begin(), paths_.end());
    for(std::string const& path : paths_) {
      std::string name(leaf(path));
#ifdef _WIN32
      wide_names_.push_back(boost::nowide::widen(name));
#endif
      names_.push_back(std::move(name));
    }
  }

  bool empty() const {
    return paths_.empty();
  }

  // Whether a directory called name might be excluded. If not, contains is
  // false for it.
  bool may_exclude(StringView name) const {
    return std::ranges::any_of(names_, [&](std::string const& excluded) {
      return same_name(excluded, name);
    });
  }
#ifdef _WIN32
  bool may_exclude(std::wstring_view name) const {
    return std::ranges::any_of(wide_names_, [&](std::wstring const& excluded) {
      return same_name(excluded, name);
    });
  }
#endif

  bool contains(StringView dir_path) const {
    if(paths_.empty()) {
      return false;
    }
#ifdef _WIN32
    return std::ranges::binary_search(paths_, normalise(dir_path));
#else
    return std::ranges::binary_search(paths_, dir_path, std::ranges::less());
#endif
  }

  // The last element of a path, after its last separator.
  template <typename Char>
  static std::basic_string_view<Char> leaf(std::basic_string_view<Char> path) {
    auto const separator = std::ranges::find_if(
        path.rbegin(),
        path.rend(),
        [](Char c) { return c == Char('/') || (kWindows && c == Char('\\')); });
    return path.substr(static_cast<std::size_t>(path.rend() - separator));
  }
  static StringView leaf(std::string const& path) {
    return leaf(StringView(path));
  }

 private:
#ifdef _WIN32
  static constexpr bool kWindows = true;
#else
  static constexpr bool kWindows = false;
#endif

  // Names stored in excluded are already lower case on Windows.
  template <typename Char>
  static bool same_name(
      std::basic_string<Char> const& excluded,
      std::basic_string_view<Char> name) {
    if(excluded.size() != name.size()) {
      return false;
    }
    if constexpr(kWindows) {
      return std::ranges::equal(excluded, name, {}, {}, [](Char c) {
        return (c >= Char('A') && c <= Char('Z'))
                   ? Char(c - Char('A') + Char('a'))
                   : c;
      });
    }
    else {
      return StringView(excluded) == name;
    }
  }

  static std::string normalise(StringView path) {
    std::string result(path);
#ifdef _WIN32
    for(char& c : result) {
      if(c == '\\') {
        c = '/';
      }
      else if(c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
    }
#endif
    return result;
  }

  std::vector<std::string> paths_;
  // The last element of each path, in the same order.
  std::vector<std::string> names_;
#ifdef _WIN32
  std::vector<std::wstring> wide_names_;
#endif
};

#ifndef _WIN32
// Puts the paths a directory enumerator gives, which have any links in the
// root resolved, such as /var as /private/var on macOS, back in terms of the
// root as it was given, which is the form exclusions are in.
class RootAsGiven {
 public:
  explicit RootAsGiven(PathView root)
      : given_(without_trailing_separators(root).string_view()) {
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): the buffer realpath fills.
    char resolved[PATH_MAX];
    resolved_ = ::realpath(given_.c_str(), resolved) ? resolved : given_;
  }

  std::string operator()(StringView path) const {
    if(given_ == resolved_ || !path.starts_with(resolved_)) {
      return std::string(path);
    }
    std::string result = given_;
    result.append(path.substr(resolved_.size()));
    return result;
  }

 private:
  std::string given_;
  std::string resolved_;
};
#endif

// The part of RecordCollector::collects that's the same for every collector:
// a scan of root reaches path if it descends into every directory between
// them, and adds path if it's something the scan records. descends is called
// for each of those directories, outermost first, and records for path.
// Root itself is always added by collect_path. Directories on the way to
// path, and path, are left out if they're excluded.
template <typename Descends, typename Records>
bool collects_below(
    PathView root,
    PathView path,
    Exclusions const& excluded,
    Descends descends,
    Records records) {
  root = without_trailing_separators(root);
  path = without_trailing_separators(path);

  auto element = path.begin();
  for(auto&& root_element : root) {
    if(element == path.end() || *element != root_element) {
      return false;
    }
    ++element;
  }

  Path current = root;
  for(; element != path.end(); ++element) {
    current /= *element;
    if(excluded.contains(PathView(current).string_view())) {
      return false;
    }
    if(std::next(element) == path.end()) {
      return records(PathView(current));
    }
    if(!descends(PathView(current))) {
      return false;
    }
  }
  return true;
}

} // namespace fsdb::detail

#endif // FSDB_SRC_COLLECTSPATH_HPP
