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
#ifndef FSDB_RECORDATTRIBUTE_HPP
#define FSDB_RECORDATTRIBUTE_HPP
#pragma once

#include <boost/describe/enum.hpp>

namespace fsdb {

// Identifies a property of a record, such as the one to sort by.
enum class RecordAttribute : int {
  None = -1,
  Name,
  Path,
  Size,
  ModifiedDate,
  CreatedDate,
  AccessedDate,
  NumRecordAttributes,
};

BOOST_DESCRIBE_ENUM(
    RecordAttribute,
    None,
    Name,
    Path,
    Size,
    ModifiedDate,
    CreatedDate,
    AccessedDate,
    NumRecordAttributes);

} // namespace fsdb

#endif // FSDB_RECORDATTRIBUTE_HPP
