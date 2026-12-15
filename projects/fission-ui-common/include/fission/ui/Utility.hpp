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
#ifndef FISSION_UTILITY_HPP
#define FISSION_UTILITY_HPP
#pragma once

#include <sstream>
#include <type_traits>
#include <utility>

#include <boost/describe.hpp>
#include <boost/mp11.hpp>
#include <boost/throw_exception.hpp>

namespace util {
// The value of an enumerator as its underlying type, as C++23's
// std::to_underlying.
template <typename Enum>
constexpr auto to_underlying(Enum e) {
  return static_cast<std::underlying_type_t<Enum>>(e);
}
} // namespace util

// Throws ExceptionType with a message streamed into it, as in
// FISSION_THROW_EXCEPTION(std::runtime_error) << "Can't open " << path;
#define FISSION_THROW_EXCEPTION(ExceptionType)                                 \
  for(std::stringstream msg;;                                                  \
      BOOST_THROW_EXCEPTION(ExceptionType(msg.str().c_str())))                 \
  msg

// The name of an enumerator of an enum described with BOOST_DESCRIBE_ENUM, or
// "(unnamed)" for a value that isn't one.
template <class E>
char const* enum_to_string(E e) {
  char const* r = "(unnamed)";

  boost::mp11::mp_for_each<boost::describe::describe_enumerators<E>>([&](auto D) {
    if(e == D.value) {
      r = D.name;
    }
  });

  return r;
}

#endif // FISSION_UTILITY_HPP
