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
#ifndef NTFS_CONFIG_HPP
#define NTFS_CONFIG_HPP

#include <boost/config.hpp> // IWYU pragma: keep
#include <cstdint>
#include <ctime>

namespace ntfs {
inline std::time_t filetime_to_time_t(std::int64_t t) {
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
} // namespace ntfs

#endif // NTFS_CONFIG_HPP