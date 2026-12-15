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
#ifndef FISSION_UI_TEST_TESTPRINTERS_HPP
#define FISSION_UI_TEST_TESTPRINTERS_HPP
#pragma once

#include <optional>
#include <ostream>

#include <boost/test/unit_test.hpp>

#include "fission/ui/DatabaseUpdater.hpp"
#include "fission/ui/IndexSettings.hpp"
#include "fission/ui/Utility.hpp"
#include "fsdb/RecordAttribute.hpp"

// Lets BOOST_TEST print values that have no operator<<.
namespace boost::test_tools::tt_detail {
template <typename T>
struct print_log_value<std::optional<T>> {
  void operator()(std::ostream& os, std::optional<T> const& value) {
    if(value) {
      os << *value;
    }
    else {
      os << "nullopt";
    }
  }
};

template <>
struct print_log_value<fsdb::RecordAttribute> {
  void operator()(std::ostream& os, fsdb::RecordAttribute value) {
    os << enum_to_string(value);
  }
};

template <>
struct print_log_value<fission::ui::DatabaseChange> {
  void operator()(std::ostream& os, fission::ui::DatabaseChange value) {
    os << enum_to_string(value);
  }
};
template <>
struct print_log_value<fission::ui::IndexSettings> {
  void operator()(std::ostream& os, fission::ui::IndexSettings const& s) {
    os << "{file_size=" << s.file_size << " directory_size=" << s.directory_size
       << " modified=" << s.modified_date << " created=" << s.created_date
       << " accessed=" << s.accessed_date << " fast_name=" << s.fast_name_sort
       << " fast_size=" << s.fast_size_sort
       << " fast_modified=" << s.fast_modified_sort
       << " fast_created=" << s.fast_created_sort
       << " fast_accessed=" << s.fast_accessed_sort << "}";
  }
};
} // namespace boost::test_tools::tt_detail

#endif // FISSION_UI_TEST_TESTPRINTERS_HPP
