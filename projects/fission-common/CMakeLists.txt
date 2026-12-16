# Copyright (c) 2026 Christopher Glover. All Rights Reserved.
#
# Licensed under the Apache License, Version 2.0 (the "License"); you may not
# use this file except in compliance with the License. You may obtain a copy of
# the License at
#
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
# WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
# License for the specific language governing permissions and limitations under
# the License.

cmake_minimum_required(VERSION 3.25)

project(fission-common LANGUAGES CXX)

find_package(Boost REQUIRED assert filesystem unit_test_framework)
find_package(absl REQUIRED)

add_library(fission_boost_assert_handler STATIC)
target_sources(fission_boost_assert_handler PRIVATE BoostAssertHandler.cpp)
target_compile_features(fission_boost_assert_handler PUBLIC cxx_std_23)

target_link_libraries(fission_boost_assert_handler PRIVATE Boost::assert
                                                           absl::log)

# Log sinks shared by the applications and the daemon.
add_library(fission_logging STATIC)
target_sources(fission_logging
  PRIVATE
    RotatingFileSink.cpp
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES include/fission/logging/RotatingFileSink.hpp
)
target_compile_features(fission_logging PUBLIC cxx_std_23)
target_link_libraries(
  fission_logging
  PUBLIC Boost::filesystem
         absl::log_entry
         absl::log_severity
         absl::log_sink)

add_executable(
  test-fission-common
  test/test-fission-common.cpp
  test/test-fission-logging-RotatingFileSink.cpp)
target_link_libraries(
  test-fission-common
  PRIVATE fission_logging
          Boost::unit_test_framework
          absl::log
          absl::log_globals
          absl::log_initialize
          fission_boost_assert_handler)
add_test(NAME test-fission-common COMMAND test-fission-common)
