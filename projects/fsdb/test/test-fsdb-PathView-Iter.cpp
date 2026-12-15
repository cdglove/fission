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
#include <string>
#include <vector>
#include "fsdb/Path.hpp"

BOOST_AUTO_TEST_SUITE(PathViewIterTests)

BOOST_AUTO_TEST_CASE(Iterators) {
  fsdb::PathView p1("a/b/c");
  std::vector<std::string> parts;
  for(auto it = p1.begin(); it != p1.end(); ++it) {
    parts.push_back(it->to_string());
  }
  BOOST_REQUIRE_EQUAL(parts.size(), 3);
  BOOST_CHECK_EQUAL(parts[0], "a");
  BOOST_CHECK_EQUAL(parts[1], "b");
  BOOST_CHECK_EQUAL(parts[2], "c");

  fsdb::PathView p2("/a/b/");
  parts.clear();
  for(auto it = p2.begin(); it != p2.end(); ++it) {
    parts.push_back(it->to_string());
  }
  BOOST_REQUIRE_EQUAL(parts.size(), 3);
  BOOST_CHECK_EQUAL(parts[0], "/");
  BOOST_CHECK_EQUAL(parts[1], "a");
  BOOST_CHECK_EQUAL(parts[2], "b");
}

BOOST_AUTO_TEST_SUITE_END()
