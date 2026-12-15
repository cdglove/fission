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
#ifndef FSDB_EXCEPTION_HPP_
#define FSDB_EXCEPTION_HPP_
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <boost/throw_exception.hpp>
#include <sstream>
#include <stdexcept>

namespace fsdb {

#define FSDB_THROW_RUNTIME_ERROR()                                             \
  for(std::stringstream msg;;                                                  \
      BOOST_THROW_EXCEPTION(std::runtime_error(msg.str().c_str())))            \
  msg

} // namespace fsdb

#endif // FSDB_EXCEPTION_HPP_
