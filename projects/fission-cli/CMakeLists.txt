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

project(fission-cli LANGUAGES CXX)

find_package(Boost REQUIRED timer)

add_executable(fission-cmd)
target_sources(fission-cmd PRIVATE main.cpp)
target_compile_features(fission-cmd PUBLIC cxx_std_20)

target_link_libraries(
  fission-cmd
  PRIVATE fsdb::database
          fsdb::collector
          Boost::algorithm
          Boost::range
          Boost::timer
          Boost::utility
          fission_boost_assert_handler)