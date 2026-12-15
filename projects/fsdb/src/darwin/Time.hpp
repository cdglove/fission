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
#ifndef FSDB_DARWIN_TIME_HPP
#define FSDB_DARWIN_TIME_HPP
#pragma once

#include <CoreFoundation/CoreFoundation.h>
#include <ctime>

namespace fsdb {
inline std::time_t to_time_t(CFDateRef date) {
  CFAbsoluteTime abs_time = CFDateGetAbsoluteTime(date);
  return static_cast<std::time_t>(abs_time + kCFAbsoluteTimeIntervalSince1970);
}
} // namespace fsdb

#endif // FSDB_DARWIN_TIME_HPP