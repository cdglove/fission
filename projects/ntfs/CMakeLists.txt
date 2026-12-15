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

project(ntfs LANGUAGES CXX VERSION 1.0)

find_package(Boost REQUIRED)
find_package(daily REQUIRED)

add_library(ntfs)

set(HEADERS
  include/ntfs/Config.hpp
  include/ntfs/MftParser.hpp
  include/ntfs/UsnParser.hpp
  include/ntfs/Volume.hpp
)

target_sources(ntfs
  PRIVATE
    src/Volume.cpp
    src/MftParser.cpp
    src/UsnParser.cpp
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES ${HEADERS}
)

target_include_directories(ntfs PRIVATE src)

target_compile_features(ntfs PUBLIC cxx_std_20)

target_link_libraries(
  ntfs
  PUBLIC Boost::assert
         Boost::core
         Boost::nowide
         Boost::config
         Boost::unordered
         Boost::winapi
         daily::utility)

add_executable(copy-mft)
target_sources(copy-mft PRIVATE src/CopyMft.cpp)
target_compile_features(copy-mft PUBLIC cxx_std_20)
target_link_libraries(copy-mft PRIVATE ntfs fission_boost_assert_handler)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(test)
endif()