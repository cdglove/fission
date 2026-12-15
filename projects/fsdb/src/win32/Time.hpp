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
#ifndef FSDB_WIN32_TIME_HPP
#define FSDB_WIN32_TIME_HPP
#pragma once

#define NOMINMAX            1
#define WIN32_LEAN_AND_MEAN 1

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <windows.h>
#include <ctime>
namespace fsdb {
inline std::time_t filetime_to_time_t(FILETIME const& ft) {
  std::int64_t t = std::int64_t(ft.dwHighDateTime) << 32 | ft.dwLowDateTime;
#if !defined(BOOST_MSVC) || BOOST_MSVC > 1300 // > VC++ 7.0
  if(t == 0) {
    return {};
  }
  t -= 116444736000000000LL;
#else
  t -= 116444736000000000;
#endif
  t /= 10000000;
  if(t < 0) {
    t = 0;
  }
  return static_cast<std::time_t>(t);
}
} // namespace fsdb

#endif // FSDB_WIN32_TIME_HPP