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
#ifndef FSDB_CONFIG_HPP
#define FSDB_CONFIG_HPP
#pragma once

#include <boost/assert.hpp> // IWYU pragma: export
#include <span>             // IWYU pragma: export
#include <string_view>      // IWYU pragma: export

namespace fsdb {

template <typename T>
using Span = std::span<T>;
using StringView = std::string_view;

} // namespace fsdb

#if FSDB_ENABLE_PROFILER
#  define FSDB_PROFILE_NODE(name)                                              \
    boost::timer::auto_cpu_timer timer_##name(                                 \
        std::cerr,                                                             \
        5,                                                                     \
        #name ": %t cpu, %w wall\n")
#  include <boost/timer/timer.hpp>
#  include <iostream>
#else
#  define FSDB_PROFILE_NODE(name)                                              \
    do {                                                                       \
    } while(false)
#endif

#ifndef FSDB_ENABLE_LOGGING
#  define FSDB_ENABLE_LOGGING 1
#endif

#ifndef FSDB_ENABLE_INTEGRITY_CHECKS
#  define FSDB_ENABLE_INTEGRITY_CHECKS 0
#endif

#ifndef FSDB_ENABLE_LEDGER_LOG
#  define FSDB_ENABLE_LEDGER_LOG 0
#endif

#if FSDB_ENABLE_INTEGRITY_CHECKS
#  ifndef FSDB_ENABLE_LEDGER_LOG
#    define FSDB_ENABLE_LEDGER_LOG 1
#  endif
#  ifdef BOOST_ASSERT_IS_VOID
#    error                                                                     \
        "FSDB_INTEGRITY_CHECK requires BOOST_ASSERT to work. "                 \
        "Enable BOOST_ASSERT either by using a debug build, "                  \
        "or define BOOST_ENABLE_ASSERT_HANDLER."
#  endif
#endif

#endif // FSDB_CONFIG_HPP
