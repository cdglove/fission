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
#ifndef FSDB_PATH_HPP
#define FSDB_PATH_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <algorithm>
#include <boost/assert.hpp>
#include <cctype>
#include <compare>
#include <cstddef>
#include <iosfwd>
#include <iterator>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace fsdb {
namespace detail {
#ifdef _WIN32
constexpr char path_preferred_separator = '\\';
// Windows takes either separator.
constexpr std::string_view path_separators = "/\\";
#else
constexpr char path_preferred_separator = '/';
// Elsewhere a backslash is part of a name.
constexpr std::string_view path_separators = "/";
#endif
// fsdb's own format, which paths are built in and the database stores. It
// only differs from the native one on Windows.
constexpr char path_separator = '/';

// string_view::substr without the range check, which throws. Callers ensure
// pos is in range, so the functions using it can be noexcept.
constexpr std::string_view slice(
    std::string_view v,
    std::size_t pos,
    std::size_t n = std::string_view::npos) noexcept {
  BOOST_ASSERT(pos <= v.size());
  return {v.data() + pos, std::min(n, v.size() - pos)};
}
} // namespace detail

class Path;
class PathView;

// Trait to identify our own types
template <typename T>
struct IsPathOrPathView : std::false_type {};
template <>
struct IsPathOrPathView<Path> : std::true_type {};
template <>
struct IsPathOrPathView<PathView> : std::true_type {};

// SFINAE helper: True if T converts to string_view AND is not a Path/PathView
template <typename T>
using EnableIfStringLike = std::enable_if_t<
    std::is_convertible_v<T const&, std::string_view> &&
        !IsPathOrPathView<std::decay_t<T>>::value,
    int>;

// ============================================================================
// Arrow Proxy
// ============================================================================
template <typename T>
struct PathArrowProxy {
  T v;
  T const* operator->() const {
    return &v;
  }
};

// ============================================================================
// PathViewIterator
// ============================================================================
class PathViewIterator {
 public:
  using iterator_category = std::bidirectional_iterator_tag;
  using value_type = PathView;
  using difference_type = std::ptrdiff_t;
  using pointer = PathArrowProxy<PathView>;
  using reference = PathView;

  PathViewIterator() = default;

  reference operator*() const;
  pointer operator->() const;

  PathViewIterator& operator++();
  PathViewIterator operator++(int);
  PathViewIterator& operator--();
  PathViewIterator operator--(int);

  bool operator==(PathViewIterator const& other) const {
    return current_.data() == other.current_.data() &&
           current_.size() == other.current_.size();
  }
  bool operator!=(PathViewIterator const& other) const {
    return !(*this == other);
  }

 private:
  friend class PathView;
  std::string_view full_path_;
  std::string_view current_;

  PathViewIterator(std::string_view full, std::string_view current)
      : full_path_(full)
      , current_(current) {
  }
};

// ============================================================================
// PathView
// ============================================================================
class PathView {
 public:
  static constexpr std::string_view separators = detail::path_separators;
  static constexpr char preferred_separator = detail::path_preferred_separator;
  static constexpr char separator = detail::path_separator;

  static constexpr bool is_separator(char c) noexcept {
    return separators.find(c) != std::string_view::npos;
  }

  using value_type = char;
  using string_type = std::string;
  using iterator = PathViewIterator;
  using const_iterator = iterator;
  using reverse_iterator = std::reverse_iterator<iterator>;
  using const_reverse_iterator = std::reverse_iterator<const_iterator>;

  constexpr PathView() noexcept = default;
  // Strings convert implicitly, as they do to std::filesystem::path.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  constexpr PathView(char const* s) noexcept
      : view_(s) {
  }
  // Strings convert implicitly, as they do to std::filesystem::path.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  constexpr PathView(std::string_view s) noexcept
      : view_(s) {
  }
  // Strings convert implicitly, as they do to std::filesystem::path.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  PathView(std::string const& s) noexcept
      : view_(s) {
  }

  // A Path converts to a view of it.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  PathView(Path const& s) noexcept;

  constexpr char const* data() const noexcept {
    return view_.data();
  }
  constexpr std::size_t size() const noexcept {
    return view_.size();
  }
  constexpr std::size_t length() const noexcept {
    return view_.size();
  }
  constexpr std::string_view string_view() const noexcept {
    return view_;
  }
  std::string string() const {
    return std::string(view_);
  }
  // In fsdb's format, with / between names.
  std::string generic_string() const {
    std::string s(view_);
    if(is_windows()) {
      std::ranges::replace(s, '\\', '/');
    }
    return s;
  }
  // In the platform's format, for the user or the system.
  std::string native_string() const {
    std::string s(view_);
    if(is_windows()) {
      std::ranges::replace(s, '/', '\\');
    }
    return s;
  }

  constexpr PathView root_name() const noexcept {
    if(is_windows() && view_.size() >= 2 && view_[1] == ':' && is_alpha(view_[0])) {
      return {detail::slice(view_, 0, 2)};
    }
    return {};
  }

  constexpr PathView root_directory() const noexcept {
    PathView const rn = root_name();
    std::string_view remaining = detail::slice(view_, rn.view_.size());
    if(!remaining.empty() && is_separator(remaining[0])) {
      return {detail::slice(remaining, 0, 1)};
    }
    return {};
  }

  constexpr PathView root_path() const noexcept {
    PathView rn = root_name();
    PathView rd = root_directory();
    return {detail::slice(view_, 0, rn.view_.size() + rd.view_.size())};
  }

  constexpr PathView relative_path() const noexcept {
    return {detail::slice(view_, root_path().view_.size())};
  }

  constexpr PathView filename() const noexcept {
    if(view_.empty()) {
      return {};
    }
    auto pos = view_.find_last_of(separators);
    return (pos == std::string_view::npos)
               ? *this
               : PathView(detail::slice(view_, pos + 1));
  }

  constexpr PathView parent_path() const noexcept {
    if(view_.empty()) {
      return {};
    }
    auto const pos = view_.find_last_of(separators);
    if(pos == std::string_view::npos) {
      return root_name();
    }
    if(pos == 0) {
      return {detail::slice(view_, 0, 1)};
    }
    PathView rp = root_path();
    if(pos < rp.view_.size()) {
      return rp;
    }
    return {detail::slice(view_, 0, pos)};
  }

  constexpr PathView extension() const noexcept {
    PathView const fn = filename();
    auto pos = fn.view_.rfind('.');
    if(pos == std::string_view::npos || pos == 0) {
      return {};
    }
    return {detail::slice(fn.view_, pos)};
  }

  constexpr PathView stem() const noexcept {
    PathView fn = filename();
    PathView ext = extension();
    return {detail::slice(fn.view_, 0, fn.view_.size() - ext.view_.size())};
  }

  constexpr bool empty() const noexcept {
    return view_.empty();
  }
  constexpr bool has_root_path() const noexcept {
    return !root_path().empty();
  }
  constexpr bool has_root_name() const noexcept {
    return !root_name().empty();
  }
  constexpr bool has_root_directory() const noexcept {
    return !root_directory().empty();
  }
  constexpr bool has_relative_path() const noexcept {
    return !relative_path().empty();
  }
  constexpr bool has_parent_path() const noexcept {
    return !parent_path().empty();
  }
  constexpr bool has_filename() const noexcept {
    return !filename().empty();
  }
  constexpr bool has_stem() const noexcept {
    return !stem().empty();
  }
  constexpr bool has_extension() const noexcept {
    return !extension().empty();
  }
  constexpr bool is_absolute() const noexcept {
    return has_root_directory() || (is_windows() && has_root_name());
  }
  constexpr bool is_relative() const noexcept {
    return !is_absolute();
  }

  iterator begin() const;
  iterator end() const;
  reverse_iterator rbegin() const {
    return reverse_iterator(end());
  }
  reverse_iterator rend() const {
    return reverse_iterator(begin());
  }

  PathView& remove_filename() {
    view_ = parent_path().string_view();
    return *this;
  }

  PathView& remove_trailing_separator() {
    if(!view_.empty() && is_separator(view_.back())) {
      // Don't strip if it's the root directory (e.g. "/" or "C:\")
      PathView rp = root_path();
      if(view_.size() > rp.size()) {
        view_ = {view_.data(), view_.size() - 1};
      }
    }
    return *this;
  }

  // Compares by name, as std::filesystem::path does: the root names, then
  // whether there's a root directory, then each name in turn. Which
  // separators are used doesn't matter, so on Windows C:\a and C:/a are the
  // same path.
  constexpr int compare(PathView p) const noexcept {
    if(view_ == p.view_) {
      return 0;
    }
    if(int const c = root_name().view_.compare(p.root_name().view_); c != 0) {
      return c < 0 ? -1 : 1;
    }
    bool const directory = has_root_directory();
    if(directory != p.has_root_directory()) {
      return directory ? 1 : -1;
    }
    NameCursor a(view_, root_path().size());
    NameCursor b(p.view_, p.root_path().size());
    while(true) {
      std::string_view x;
      std::string_view y;
      bool const has_x = a.next(x);
      bool const has_y = b.next(y);
      if(!has_x || !has_y) {
        if(has_x == has_y) {
          return 0;
        }
        return has_x ? 1 : -1;
      }
      if(int const c = x.compare(y); c != 0) {
        return c < 0 ? -1 : 1;
      }
    }
  }

  friend constexpr bool operator==(PathView a, PathView b) noexcept {
    return a.compare(b) == 0;
  }
  friend constexpr bool operator!=(PathView a, PathView b) noexcept {
    return a.compare(b) != 0;
  }
  friend constexpr bool operator<(PathView a, PathView b) noexcept {
    return a.compare(b) < 0;
  }
  friend constexpr bool operator<=(PathView a, PathView b) noexcept {
    return a.compare(b) <= 0;
  }
  friend constexpr bool operator>(PathView a, PathView b) noexcept {
    return a.compare(b) > 0;
  }
  friend constexpr bool operator>=(PathView a, PathView b) noexcept {
    return a.compare(b) >= 0;
  }

  // Strings are compared as paths.
  template <typename T, EnableIfStringLike<T> = 0>
  friend constexpr bool operator==(PathView a, T const& b) noexcept {
    return a.compare(std::string_view(b)) == 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend constexpr bool operator==(T const& a, PathView b) noexcept {
    return PathView(std::string_view(a)).compare(b) == 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend constexpr bool operator!=(PathView a, T const& b) noexcept {
    return !(a == b);
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend constexpr bool operator!=(T const& a, PathView b) noexcept {
    return !(a == b);
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend constexpr bool operator<(PathView a, T const& b) noexcept {
    return a.compare(std::string_view(b)) < 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend constexpr bool operator<(T const& a, PathView b) noexcept {
    return PathView(std::string_view(a)).compare(b) < 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend constexpr bool operator<=(PathView a, T const& b) noexcept {
    return a.compare(std::string_view(b)) <= 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend constexpr bool operator<=(T const& a, PathView b) noexcept {
    return PathView(std::string_view(a)).compare(b) <= 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend constexpr bool operator>(PathView a, T const& b) noexcept {
    return a.compare(std::string_view(b)) > 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend constexpr bool operator>(T const& a, PathView b) noexcept {
    return PathView(std::string_view(a)).compare(b) > 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend constexpr bool operator>=(PathView a, T const& b) noexcept {
    return a.compare(std::string_view(b)) >= 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend constexpr bool operator>=(T const& a, PathView b) noexcept {
    return PathView(std::string_view(a)).compare(b) >= 0;
  }

 private:
  // Steps through the names after the root path, as iterating does: runs of
  // separators count as one, and trailing ones give an empty name last.
  class NameCursor {
   public:
    constexpr NameCursor(std::string_view view, std::size_t start) noexcept
        : view_(view)
        , pos_(skip_separators(view, start)) {
    }

    constexpr bool next(std::string_view& name) noexcept {
      if(pos_ < view_.size()) {
        std::size_t end = view_.find_first_of(separators, pos_);
        if(end == std::string_view::npos) {
          end = view_.size();
        }
        name = detail::slice(view_, pos_, end - pos_);
        pos_ = skip_separators(view_, end);
        trailing_ = end < view_.size();
        return true;
      }
      if(trailing_) {
        trailing_ = false;
        name = {};
        return true;
      }
      return false;
    }

   private:
    static constexpr std::size_t skip_separators(
        std::string_view view,
        std::size_t from) noexcept {
      std::size_t const pos = view.find_first_not_of(separators, from);
      return pos == std::string_view::npos ? view.size() : pos;
    }

    std::string_view view_;
    std::size_t pos_;
    bool trailing_ = false;
  };

  std::string_view view_;
  static constexpr bool is_windows() noexcept {
    return preferred_separator == '\\';
  }

  // Custom constexpr isalpha to avoid <cctype> locale dependency constexpr issues
  static constexpr bool is_alpha(char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
  }
};

std::ostream& operator<<(std::ostream& os, PathView const& pv);

// ============================================================================
// PathViewIterator Inline Definitions
// ============================================================================
inline PathViewIterator::reference PathViewIterator::operator*() const {
  return {current_};
}
inline PathViewIterator::pointer PathViewIterator::operator->() const {
  return PathArrowProxy<PathView>{PathView(current_)};
}

inline PathViewIterator& PathViewIterator::operator++() {
  if(current_.data() == nullptr) {
    return *this; // Already at end
  }

  std::size_t const offset = (current_.data() - full_path_.data()) +
                             current_.size();

  if(offset >= full_path_.size()) {
    // Transition to end()
    current_ = std::string_view(nullptr, 0);
    return *this;
  }

  std::size_t const start = full_path_.find_first_not_of(PathView::separators, offset);

  if(start == std::string_view::npos) {
    // Trailing separators found! Yield the empty directory marker.
    current_ = std::string_view(full_path_.data() + full_path_.size(), 0);
  }
  else {
    std::size_t end = full_path_.find_first_of(PathView::separators, start);
    if(end == std::string_view::npos) {
      end = full_path_.size();
    }
    current_ = full_path_.substr(start, end - start);
  }
  return *this;
}

inline PathViewIterator PathViewIterator::operator++(int) {
  PathViewIterator tmp = *this;
  ++(*this);
  return tmp;
}

inline PathViewIterator& PathViewIterator::operator--() {
  if(current_.data() == nullptr) {
    // Stepping backward from end()
    if(full_path_.empty()) {
      return *this;
    }
    PathView const rp = PathView(full_path_).root_path();
    if(PathView::is_separator(full_path_.back())) {
      if(rp.size() == full_path_.size()) {
        current_ = rp.string_view(); // e.g., "/"
        return *this;
      }
      // Yield the trailing empty directory marker
      current_ = std::string_view(full_path_.data() + full_path_.size(), 0);
      return *this;
    }
  }

  std::size_t const current_offset = (current_.data() == nullptr)
                                         ? full_path_.size()
                                         : (current_.data() - full_path_.data());

  if(current_offset == 0) {
    return *this; // Already at begin()
  }

  std::size_t const end_idx = full_path_.find_last_not_of(
      PathView::separators,
      current_offset - 1);

  if(end_idx == std::string_view::npos) {
    PathView rp = PathView(full_path_).root_path();
    current_ = rp.string_view();
    return *this;
  }

  std::size_t start_idx = full_path_.find_last_of(PathView::separators, end_idx);
  start_idx = (start_idx == std::string_view::npos) ? 0 : start_idx + 1;

  PathView const rp = PathView(full_path_).root_path();
  if(start_idx < rp.size()) {
    current_ = rp.string_view();
    return *this;
  }

  current_ = full_path_.substr(start_idx, end_idx - start_idx + 1);
  return *this;
}

inline PathViewIterator PathViewIterator::operator--(int) {
  PathViewIterator tmp = *this;
  --(*this);
  return tmp;
}

inline PathViewIterator PathView::begin() const {
  if(view_.empty()) {
    return end();
  }

  PathView const rp = root_path();
  if(!rp.empty()) {
    return {view_, rp.view_};
  }

  PathViewIterator it(view_, detail::slice(view_, 0, 0));
  return ++it;
}

inline PathViewIterator PathView::end() const {
  // end() is distinctly marked by a nullptr data payload
  return {view_, std::string_view(nullptr, 0)};
}

// ============================================================================
// Path
// ============================================================================
class Path {
 public:
  static constexpr char preferred_separator = detail::path_preferred_separator;
  static constexpr char separator = detail::path_separator;
  using value_type = char;
  using string_type = std::string;
  using iterator = PathView::iterator;
  using const_iterator = PathView::const_iterator;
  using reverse_iterator = PathView::reverse_iterator;
  using const_reverse_iterator = PathView::const_reverse_iterator;

  Path() = default;
  // Strings convert implicitly, as they do to std::filesystem::path.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  Path(char const* s)
      : path_(s) {
  }
  // Strings convert implicitly, as they do to std::filesystem::path.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  Path(std::string s)
      : path_(std::move(s)) {
  }
  // Strings convert implicitly, as they do to std::filesystem::path.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  Path(std::string_view s)
      : path_(s) {
  }
  // A view converts to a Path, as strings do.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  Path(PathView pv)
      : path_(pv.string_view()) {
  }

  template <class InputIterator>
  Path(InputIterator first, InputIterator last)
      : path_(first, last) {
  }

  Path& operator=(char const* s) {
    path_ = s;
    return *this;
  }
  Path& operator=(std::string s) {
    path_ = std::move(s);
    return *this;
  }
  Path& operator=(std::string_view s) {
    path_ = s;
    return *this;
  }
  Path& operator=(PathView pv) {
    path_ = pv.string_view();
    return *this;
  }

  std::size_t size() const noexcept {
    return path_.size();
  }
  std::size_t length() const noexcept {
    return path_.size();
  }
  std::string_view string_view() const noexcept {
    return path_;
  }
  std::string const& string() const noexcept {
    return path_;
  }
  char const* c_str() const noexcept {
    return path_.c_str();
  }
  char const* data() const noexcept {
    return path_.data();
  }

  // In fsdb's format, with / between names.
  std::string generic_string() const {
    return PathView(path_).generic_string();
  }
  // In the platform's format, for the user or the system.
  std::string native_string() const {
    return PathView(path_).native_string();
  }

  bool empty() const noexcept {
    return path_.empty();
  }
  PathView root_name() const noexcept {
    return PathView(path_).root_name();
  }
  PathView root_directory() const noexcept {
    return PathView(path_).root_directory();
  }
  PathView root_path() const noexcept {
    return PathView(path_).root_path();
  }
  PathView relative_path() const noexcept {
    return PathView(path_).relative_path();
  }
  PathView parent_path() const noexcept {
    return PathView(path_).parent_path();
  }
  PathView filename() const noexcept {
    return PathView(path_).filename();
  }
  PathView stem() const noexcept {
    return PathView(path_).stem();
  }
  PathView extension() const noexcept {
    return PathView(path_).extension();
  }

  bool has_root_path() const noexcept {
    return PathView(path_).has_root_path();
  }
  bool has_root_name() const noexcept {
    return PathView(path_).has_root_name();
  }
  bool has_root_directory() const noexcept {
    return PathView(path_).has_root_directory();
  }
  bool has_relative_path() const noexcept {
    return PathView(path_).has_relative_path();
  }
  bool has_parent_path() const noexcept {
    return PathView(path_).has_parent_path();
  }
  bool has_filename() const noexcept {
    return PathView(path_).has_filename();
  }
  bool has_stem() const noexcept {
    return PathView(path_).has_stem();
  }
  bool has_extension() const noexcept {
    return PathView(path_).has_extension();
  }
  bool is_absolute() const noexcept {
    return PathView(path_).is_absolute();
  }
  bool is_relative() const noexcept {
    return PathView(path_).is_relative();
  }

  iterator begin() const {
    return PathView(path_).begin();
  }
  iterator end() const {
    return PathView(path_).end();
  }
  reverse_iterator rbegin() const {
    return PathView(path_).rbegin();
  }
  reverse_iterator rend() const {
    return PathView(path_).rend();
  }

  void clear() noexcept {
    path_.clear();
  }

  // Changes the separators to the platform's own, which only does anything
  // on Windows.
  Path& make_preferred() {
    if(preferred_separator == '\\') {
      std::ranges::replace(path_, '/', '\\');
    }
    return *this;
  }

  Path& remove_filename() {
    path_ = parent_path().string_view();
    return *this;
  }

  Path& remove_trailing_separator() {
    if(!path_.empty() && PathView::is_separator(path_.back())) {
      // Don't strip if it's the root directory (e.g. "/" or "C:\")
      PathView rp = root_path();
      if(path_.size() > rp.size()) {
        path_.pop_back();
      }
    }
    return *this;
  }

  Path& replace_filename(PathView replacement) {
    remove_filename();
    return *this /= replacement;
  }

  Path& replace_extension(PathView new_extension = PathView()) {
    PathView const ext = extension();
    if(!ext.empty()) {
      path_.erase(path_.size() - ext.size());
    }
    if(!new_extension.empty() && new_extension.string_view()[0] != '.') {
      path_ += '.';
    }
    path_.append(new_extension.string_view());
    return *this;
  }

  void swap(Path& rhs) noexcept {
    path_.swap(rhs.path_);
  }

  Path& append(PathView p) {
    return *this /= p;
  }

  Path& operator/=(PathView p) {
    if(p.empty()) {
      return *this;
    }
    if(!path_.empty() && !PathView::is_separator(path_.back()) &&
       (p.size() != 1 || !PathView::is_separator(p.string_view()[0]))) {
      path_ += separator;
    }
    path_.append(p.string_view());
    return *this;
  }

  Path& concat(PathView p) {
    return *this += p;
  }

  void reserve(std::size_t n) {
    path_.reserve(n);
  }

  Path& operator+=(PathView p) {
    path_.append(p.string_view());
    return *this;
  }

  Path lexically_normal() const {
    if(path_.empty()) {
      return {};
    }

    std::vector<PathView> elements;
    PathView const view(path_);
    bool const is_abs = view.is_absolute();
    PathView const rp = view.root_path();

    for(PathView const part : view) {
      if(part == "." || part == rp) {
        continue;
      }
      if(part == "..") {
        if(!elements.empty() && elements.back() != "..") {
          elements.pop_back();
        }
        else if(!is_abs) {
          elements.push_back(part);
        }
      }
      else {
        elements.push_back(part);
      }
    }

    Path result;
    if(!rp.empty()) {
      result += rp;
    }

    for(size_t i = 0; i < elements.size(); ++i) {
      if((i > 0 || !rp.empty()) && (!PathView::is_separator(result.path_.back()))) {
        result.path_ += separator;
      }

      result += elements[i];
    }

    if(result.empty()) {
      result = ".";
    }
    return result;
  }

  Path lexically_relative(PathView base) const {
    Path const a = lexically_normal();
    Path const b = Path(base).lexically_normal();

    if(a.root_name() != b.root_name() || a.is_absolute() != b.is_absolute()) {
      return {}; // Cannot be made relative
    }

    auto a_it = a.begin();
    auto const a_end = a.end();
    auto b_it = b.begin();
    auto const b_end = b.end();

    // Skip the common prefix
    while(a_it != a_end && b_it != b_end && *a_it == *b_it) {
      ++a_it;
      ++b_it;
    }

    if(a_it == a_end && b_it == b_end) {
      return {"."};
    }

    Path result;
    // Step up for the remaining directories in base
    for(; b_it != b_end; ++b_it) {
      if(*b_it != ".") {
        result /= "..";
      }
    }
    // Step down into the target path
    for(; a_it != a_end; ++a_it) {
      result /= *a_it;
    }

    return result;
  }

  Path lexically_proximate(PathView base) const {
    Path rel = lexically_relative(base);
    return rel.empty() ? *this : rel;
  }

  // ---------------------------------------------------------
  // SFINAE & Hidden Friend Comparisons (Zero Allocation)
  // ---------------------------------------------------------
  // Compares by name. See PathView::compare.
  int compare(PathView p) const noexcept {
    return PathView(path_).compare(p);
  }

  friend bool operator==(Path const& a, Path const& b) noexcept {
    return a.compare(b) == 0;
  }
  friend bool operator==(Path const& a, PathView b) noexcept {
    return a.compare(b) == 0;
  }
  friend bool operator==(PathView a, Path const& b) noexcept {
    return a.compare(b) == 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend bool operator==(Path const& a, T const& b) noexcept {
    return a.compare(std::string_view(b)) == 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend bool operator==(T const& a, Path const& b) noexcept {
    return PathView(std::string_view(a)).compare(b) == 0;
  }

  friend bool operator!=(Path const& a, Path const& b) noexcept {
    return a.compare(b) != 0;
  }
  friend bool operator!=(Path const& a, PathView b) noexcept {
    return a.compare(b) != 0;
  }
  friend bool operator!=(PathView a, Path const& b) noexcept {
    return a.compare(b) != 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend bool operator!=(Path const& a, T const& b) noexcept {
    return a.compare(std::string_view(b)) != 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend bool operator!=(T const& a, Path const& b) noexcept {
    return PathView(std::string_view(a)).compare(b) != 0;
  }

  friend bool operator<(Path const& a, Path const& b) noexcept {
    return a.compare(b) < 0;
  }
  friend bool operator<(Path const& a, PathView b) noexcept {
    return a.compare(b) < 0;
  }
  friend bool operator<(PathView a, Path const& b) noexcept {
    return a.compare(b) < 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend bool operator<(Path const& a, T const& b) noexcept {
    return a.compare(std::string_view(b)) < 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend bool operator<(T const& a, Path const& b) noexcept {
    return PathView(std::string_view(a)).compare(b) < 0;
  }

  friend bool operator<=(Path const& a, Path const& b) noexcept {
    return a.compare(b) <= 0;
  }
  friend bool operator<=(Path const& a, PathView b) noexcept {
    return a.compare(b) <= 0;
  }
  friend bool operator<=(PathView a, Path const& b) noexcept {
    return a.compare(b) <= 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend bool operator<=(Path const& a, T const& b) noexcept {
    return a.compare(std::string_view(b)) <= 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend bool operator<=(T const& a, Path const& b) noexcept {
    return PathView(std::string_view(a)).compare(b) <= 0;
  }

  friend bool operator>(Path const& a, Path const& b) noexcept {
    return a.compare(b) > 0;
  }
  friend bool operator>(Path const& a, PathView b) noexcept {
    return a.compare(b) > 0;
  }
  friend bool operator>(PathView a, Path const& b) noexcept {
    return a.compare(b) > 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend bool operator>(Path const& a, T const& b) noexcept {
    return a.compare(std::string_view(b)) > 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend bool operator>(T const& a, Path const& b) noexcept {
    return PathView(std::string_view(a)).compare(b) > 0;
  }

  friend bool operator>=(Path const& a, Path const& b) noexcept {
    return a.compare(b) >= 0;
  }
  friend bool operator>=(Path const& a, PathView b) noexcept {
    return a.compare(b) >= 0;
  }
  friend bool operator>=(PathView a, Path const& b) noexcept {
    return a.compare(b) >= 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend bool operator>=(Path const& a, T const& b) noexcept {
    return a.compare(std::string_view(b)) >= 0;
  }
  template <typename T, EnableIfStringLike<T> = 0>
  friend bool operator>=(T const& a, Path const& b) noexcept {
    return PathView(std::string_view(a)).compare(b) >= 0;
  }

 private:
  std::string path_;
};

inline PathView::PathView(Path const& s) noexcept
    : view_(s.string_view()) {
}

// ============================================================================
// Global Operators
// ============================================================================
inline Path operator/(Path const& lhs, PathView rhs) {
  Path result = lhs;
  result /= rhs;
  return result;
}

inline void swap(Path& lhs, Path& rhs) noexcept {
  lhs.swap(rhs);
}

std::ostream& operator<<(std::ostream& os, Path const& p);

} // namespace fsdb

#endif // FSDB_PATH_HPP