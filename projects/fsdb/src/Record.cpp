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
#include "fsdb/Record.hpp"

#include <iostream>

#include "Access.hpp"
#include "fsdb/Database.hpp"

namespace fsdb {

std::ostream& operator<<(std::ostream& out, File file) {
  return out << "F" << detail::Access::slot(file);
}

std::ostream& operator<<(std::ostream& out, Directory directory) {
  return out << "D" << detail::Access::slot(directory);
}

std::ostream& operator<<(std::ostream& out, Record rec) {
  return out << (rec.is_directory() ? "D" : "F") << detail::Access::slot(rec);
}

std::size_t hash_value(File file) {
  return detail::Access::slot(file);
}

std::size_t hash_value(Directory directory) {
  return detail::Access::slot(directory);
}

std::size_t hash_value(Record rec) {
  return detail::Access::raw(rec);
}

} // namespace fsdb
