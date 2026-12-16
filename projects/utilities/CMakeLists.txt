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

project(fission-utilities LANGUAGES CXX)

if(WIN32)
  add_executable(fs-to-csv)
  target_sources(fs-to-csv PRIVATE FsToCsv.cpp)
  target_compile_features(fs-to-csv PUBLIC cxx_std_23)
  target_link_libraries(
    fs-to-csv
    PRIVATE fsdb::database
            fsdb::collector
            fission_boost_assert_handler)

  add_executable(read-mft-libntfs)
  target_sources(read-mft-libntfs PRIVATE ReadMftLibNtfs.cpp)
  target_compile_features(read-mft-libntfs PUBLIC cxx_std_23)
  target_link_libraries(read-mft-libntfs PRIVATE ntfs
                                                 fission_boost_assert_handler)
endif()