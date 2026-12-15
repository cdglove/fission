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
#include <boost/test/included/unit_test.hpp>
#include <string>
#include <string_view>
#include <vector>
#include "fsdb/Path.hpp"

using fsdb::Path;
using fsdb::PathView;

// ---------------------------------------------------------
// Compile-Time Tests for PathView
// ---------------------------------------------------------
// 1. Basic Linux-style absolute paths
static_assert(PathView("/usr/bin/gcc").filename() == "gcc", "Filename failed");
static_assert(
    PathView("/usr/bin/gcc").parent_path() == "/usr/bin",
    "Parent path failed");
static_assert(PathView("/usr/bin/gcc").stem() == "gcc", "Stem failed");
static_assert(PathView("/usr/bin/gcc").extension().empty(), "Extension failed");
static_assert(PathView("/usr/bin/gcc").is_absolute(), "Absolute check failed");

// 2. Extensions and Stems (including multiple extensions)
static_assert(
    PathView("archive.tar.gz").filename() == "archive.tar.gz",
    "Filename failed");
static_assert(
    PathView("archive.tar.gz").stem() == "archive.tar",
    "Multi-ext stem failed");
static_assert(
    PathView("archive.tar.gz").extension() == ".gz",
    "Multi-ext extension failed");
static_assert(
    PathView("file.txt").extension() == ".txt",
    "Basic extension failed");

// 3. Edge Cases: Hidden files (dotfiles)
static_assert(
    PathView(".gitignore").filename() == ".gitignore",
    "Dotfile filename failed");
static_assert(
    PathView(".gitignore").stem() == ".gitignore",
    "Dotfile stem failed");
static_assert(
    PathView(".gitignore").extension().empty(),
    "Dotfile extension should be empty");

// 4. Edge Cases: Root directories and trailing separators
static_assert(PathView("/").filename().empty(), "Root filename should be empty");
static_assert(PathView("/").parent_path() == "/", "Root parent should be root");
static_assert(
    PathView("dir/").filename().empty(),
    "Trailing slash filename should be empty");
static_assert(
    PathView("dir/").parent_path() == "dir",
    "Trailing slash parent path failed");

// 5. Windows-style paths, which only Windows reads that way
#ifdef _WIN32
static_assert(
    PathView("C:\\Windows\\System32\\cmd.exe").filename() == "cmd.exe",
    "Win filename failed");
static_assert(
    PathView("C:\\Windows\\System32\\cmd.exe").parent_path() ==
        "C:\\Windows\\System32",
    "Win parent failed");
static_assert(
    PathView("C:\\Windows\\System32\\cmd.exe").extension() == ".exe",
    "Win extension failed");
static_assert(
    PathView("C:\\Windows\\System32\\cmd.exe").is_absolute() == true,
    "Win absolute check failed");
static_assert(
    PathView("C:\\a") == "C:/a",
    "Win separators should be equivalent");
#else
// Elsewhere a backslash is part of a name, and there are no drive letters.
static_assert(
    PathView("C:\\Windows\\cmd.exe").filename() == "C:\\Windows\\cmd.exe",
    "Backslash should be part of the name");
static_assert(
    !PathView("C:\\Windows\\cmd.exe").is_absolute(),
    "Drive letters are only absolute on Windows");
static_assert(PathView("a\\b") != "a/b", "Backslash shouldn't separate");
#endif

// 6. Relative paths and empty states
static_assert(
    !PathView("src/main.cpp").is_absolute(),
    "Relative path check failed");
static_assert(
    PathView("main.cpp").parent_path().empty(),
    "No parent path should be empty");
static_assert(PathView("").empty(), "Empty check failed");

// ---------------------------------------------------------
// Runtime Tests: PathView Iteration
// ---------------------------------------------------------
BOOST_AUTO_TEST_SUITE(PathView_Iteration_Tests)

BOOST_AUTO_TEST_CASE(IteratesRelativePath) {
  PathView p("src/module/file.cpp");
  std::vector<std::string_view> segments;
  for(PathView segment : p) {
    segments.push_back(segment.string_view());
  }

  BOOST_REQUIRE_EQUAL(segments.size(), 3);
  BOOST_TEST(segments[0] == "src");
  BOOST_TEST(segments[1] == "module");
  BOOST_TEST(segments[2] == "file.cpp");
}

BOOST_AUTO_TEST_CASE(IteratesAbsolutePath) {
  PathView p("/usr/local/bin");
  std::vector<std::string_view> segments;
  for(PathView segment : p) {
    segments.push_back(segment.string_view());
  }

  BOOST_REQUIRE_EQUAL(segments.size(), 4);
  BOOST_TEST(segments[0] == "/");
  BOOST_TEST(segments[1] == "usr");
  BOOST_TEST(segments[2] == "local");
  BOOST_TEST(segments[3] == "bin");
}

BOOST_AUTO_TEST_CASE(SkipsConsecutiveSeparators) {
  // "foo//bar///baz" is parsed identically to "foo/bar/baz", as is
  // "foo//bar\\\\baz" on Windows.
#ifdef _WIN32
  PathView p("foo//bar\\\\baz");
#else
  PathView p("foo//bar///baz");
#endif
  std::vector<std::string_view> segments;
  for(PathView segment : p) {
    segments.push_back(segment.string_view());
  }

  BOOST_REQUIRE_EQUAL(segments.size(), 3);
  BOOST_TEST(segments[0] == "foo");
  BOOST_TEST(segments[1] == "bar");
  BOOST_TEST(segments[2] == "baz");
}

BOOST_AUTO_TEST_CASE(HandlesTrailingSeparators) {
  PathView p("dir/");
  std::vector<std::string_view> segments;
  for(PathView segment : p) {
    segments.push_back(segment.string_view());
  }

  // std::filesystem style iteration typically yields an empty element
  // at the end for trailing slashes, marking a directory.
  BOOST_REQUIRE_EQUAL(segments.size(), 2);
  BOOST_TEST(segments[0] == "dir");
  BOOST_TEST(segments[1].empty());
}

BOOST_AUTO_TEST_SUITE_END()

// ---------------------------------------------------------
// Runtime Tests: Path Lexical Normalization
// ---------------------------------------------------------
BOOST_AUTO_TEST_SUITE(Path_Normalization_Tests)

BOOST_AUTO_TEST_CASE(CollapsesDotAndDotDot) {
  Path p("a/b/.././c");
  Path normalized = p.lexically_normal();

  BOOST_TEST(normalized.string() == "a/c");
}

BOOST_AUTO_TEST_CASE(PreservesUpwardRelativePaths) {
  // If the path is relative, ".." at the top level cannot be collapsed
  Path p("a/../../b");
  Path normalized = p.lexically_normal();

  BOOST_TEST(normalized.string() == "../b");
}

BOOST_AUTO_TEST_CASE(DiscardsUpwardTraversalsPastRoot) {
  // If the path is absolute, traversing up past root just stays at root
  Path p("/a/../../b");
  Path normalized = p.lexically_normal();

  BOOST_TEST(normalized.string() == "/b");
}

BOOST_AUTO_TEST_CASE(NormalizesToDotWhenEmpty) {
  // A path that collapses completely resolves to the current directory "."
  Path p("a/..");
  Path normalized = p.lexically_normal();

  BOOST_TEST(normalized.string() == ".");
}

BOOST_AUTO_TEST_CASE(CleansConsecutiveAndMixedSeparators) {
  // Normalization should strip out redundant separators and use fsdb's, /.
#ifdef _WIN32
  Path p("a//b\\c/./d");
#else
  Path p("a//b/c/./d");
#endif
  Path normalized = p.lexically_normal();

  BOOST_TEST(normalized.string() == "a/b/c/d");
}

BOOST_AUTO_TEST_SUITE_END()

// ---------------------------------------------------------
// Runtime Tests: Path Comparison and Formats
// ---------------------------------------------------------
BOOST_AUTO_TEST_SUITE(Path_Comparison_Tests)

BOOST_AUTO_TEST_CASE(ComparesByName) {
  BOOST_TEST(Path("a//b") == Path("a/b"));
  BOOST_TEST(Path("a/b") == "a/b");
  // A trailing separator is an empty name, as with std::filesystem::path.
  BOOST_TEST(Path("a/b/") != Path("a/b"));
  BOOST_TEST(Path("/a") != Path("a"));
  // Ordered name by name, so a is before a-b even though / sorts after -.
  BOOST_TEST(Path("a/b") < Path("a-b"));
  BOOST_TEST(Path("a") < Path("a/b"));
}

BOOST_AUTO_TEST_CASE(ComparesSeparatorsByPlatform) {
#ifdef _WIN32
  BOOST_TEST(Path("C:\\Users\\x") == Path("C:/Users/x"));
  BOOST_TEST(PathView("a\\b") == "a/b");
#else
  BOOST_TEST(Path("a\\b") != Path("a/b"));
#endif
}

BOOST_AUTO_TEST_CASE(ConvertsBetweenFormats) {
#ifdef _WIN32
  BOOST_TEST(Path("C:/Users/x").native_string() == "C:\\Users\\x");
  BOOST_TEST(Path("C:\\Users\\x").generic_string() == "C:/Users/x");
#else
  // Only Windows has another format, and a backslash is part of a name.
  BOOST_TEST(Path("/a/b\\c").native_string() == "/a/b\\c");
  BOOST_TEST(Path("/a/b\\c").generic_string() == "/a/b\\c");
#endif
  BOOST_TEST((Path("a") / "b").string() == "a/b");
}

BOOST_AUTO_TEST_SUITE_END()

// ---------------------------------------------------------
// Runtime Tests: PathView Reverse Iteration
// ---------------------------------------------------------
BOOST_AUTO_TEST_SUITE(PathView_Reverse_Iteration_Tests)

BOOST_AUTO_TEST_CASE(ReverseIteratesStandardPath) {
  PathView p("src/module/file.cpp");
  std::vector<std::string_view> segments;

  // std::reverse_iterator automatically maps ++ to the underlying iterator's --
  for(auto it = p.rbegin(); it != p.rend(); ++it) {
    segments.push_back(it->string_view());
  }

  BOOST_REQUIRE_EQUAL(segments.size(), 3);
  BOOST_TEST(segments[0] == "file.cpp");
  BOOST_TEST(segments[1] == "module");
  BOOST_TEST(segments[2] == "src");
}

BOOST_AUTO_TEST_CASE(ReverseIteratesTrailingSlash) {
  // Forward yields: "foo", "bar", ""
  // Reverse should yield: "", "bar", "foo"
  PathView p("foo/bar/");
  std::vector<std::string_view> segments;

  for(auto it = p.rbegin(); it != p.rend(); ++it) {
    segments.push_back(it->string_view());
  }

  BOOST_REQUIRE_EQUAL(segments.size(), 3);
  BOOST_TEST(segments[0].empty());
  BOOST_TEST(segments[1] == "bar");
  BOOST_TEST(segments[2] == "foo");
}

BOOST_AUTO_TEST_CASE(ReverseIteratesDotsAndConsecutiveSlashes) {
  PathView p("./a//../b");
  std::vector<std::string_view> segments;

  for(auto it = p.rbegin(); it != p.rend(); ++it) {
    segments.push_back(it->string_view());
  }

  // Consecutive slashes are ignored, dots are treated as normal segments
  BOOST_REQUIRE_EQUAL(segments.size(), 4);
  BOOST_TEST(segments[0] == "b");
  BOOST_TEST(segments[1] == "..");
  BOOST_TEST(segments[2] == "a");
  BOOST_TEST(segments[3] == ".");
}

BOOST_AUTO_TEST_CASE(ReverseIteratesLinuxRootPath) {
  PathView p("/usr/lib");
  std::vector<std::string_view> segments;

  for(auto it = p.rbegin(); it != p.rend(); ++it) {
    segments.push_back(it->string_view());
  }

  BOOST_REQUIRE_EQUAL(segments.size(), 3);
  BOOST_TEST(segments[0] == "lib");
  BOOST_TEST(segments[1] == "usr");
  BOOST_TEST(segments[2] == "/");
}

#ifdef _WIN32
BOOST_AUTO_TEST_CASE(ReverseIteratesWindowsRootPathWithTrailingSlash) {
  PathView p("C:\\Windows\\");
  std::vector<std::string_view> segments;

  for(auto it = p.rbegin(); it != p.rend(); ++it) {
    segments.push_back(it->string_view());
  }

  BOOST_REQUIRE_EQUAL(segments.size(), 3);
  BOOST_TEST(segments[0] == "");
  BOOST_TEST(segments[1] == "Windows");
  BOOST_TEST(segments[2] == "C:\\"); // Root path stays intact
}
#endif

BOOST_AUTO_TEST_CASE(ReverseIteratesPureRoot) {
  PathView p("/");
  std::vector<std::string_view> segments;

  for(auto it = p.rbegin(); it != p.rend(); ++it) {
    segments.push_back(it->string_view());
  }

  BOOST_REQUIRE_EQUAL(segments.size(), 1);
  BOOST_TEST(segments[0] == "/");
}

BOOST_AUTO_TEST_SUITE_END()