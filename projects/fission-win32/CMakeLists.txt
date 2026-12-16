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

project(fission-win32 LANGUAGES CXX)

find_package(Boost REQUIRED iostreams serialization)
find_package(absl REQUIRED)
find_package(daily REQUIRED)

set(HEADERS
  src/Application.hpp
  src/ArrangeColumnsDialog.hpp
  src/ComPtr.hpp
  src/MainWindow.hpp
  src/OptionsDialog.hpp
  src/RecordListView.hpp
  src/Win32Util.hpp
)

set(SOURCES
  config/fission.manifest
  src/Application.cpp
  src/ArrangeColumnsDialog.cpp
  src/ComPtr.cpp
  src/Fission.rc
  src/MainWindow.cpp
  src/OptionsDialog.cpp
  src/RecordListView.cpp
  src/Win32Util.cpp
  src/main.cpp
)

add_executable(fission WIN32 ${SOURCES} ${HEADERS})

target_compile_features(fission PUBLIC cxx_std_23)

if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
   AND CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
  target_compile_definitions(
    fission PUBLIC BOOST_ASIO_HAS_WORKING_EXPRESSION_SFINAE=1)
endif()

target_compile_definitions(
  fission
  PUBLIC _CRT_SECURE_NO_DEPRECATE
         _WIN32_WINNT=0x0A00
         WIN32_LEAN_AND_MEAN
         UNICODE
         _UNICODE)

target_link_libraries(
  fission
  PUBLIC fission-ui-common
         fission_logging
         fission-ui-backend
         fsdb::database
         daily::memory_new
         absl::log
         absl::log_entry
         absl::log_globals
         absl::log_initialize
         absl::log_sink
         absl::log_sink_registry
         Boost::asio
         Boost::circular_buffer
         Boost::filesystem
         Boost::iostreams
         Boost::serialization
         Boost::scope_exit
         Boost::thread
         Boost::timer
         Boost::nowide
         fission_boost_assert_handler
         comctl32
         shell32
         ole32
         shlwapi
         advapi32
         uxtheme)

if(MSVC)
  target_link_options(fission PRIVATE "/ENTRY:wWinMainCRTStartup")
endif()

install(TARGETS fission DESTINATION .)
