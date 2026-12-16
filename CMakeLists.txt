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
cmake_minimum_required(VERSION 3.28)
project(fission CXX)

set(CMAKE_INSTALL_PREFIX "${CMAKE_SOURCE_DIR}/_install")
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_OBJCXX_STANDARD 23)
# Nothing here uses C++20 modules. Without this, CMake runs a dependency scan
# before compiling each file of targets that require CMake 3.28 policies, such
# as wxWidgets, and the scans can't be cached.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(FETCHCONTENT_QUIET FALSE)

find_program(CLANG_TIDY_PATH NAMES clang-tidy)
if(CLANG_TIDY_PATH)
  message(STATUS "Found clang-tidy in ${CLANG_TIDY_PATH}")
  #set(CMAKE_CXX_CLANG_TIDY "clang-tidy;-checks=-*,misc-include-cleaner,bugprone-*")
endif()

find_program(IWYU_PATH NAMES include-what-you-use)
if(IWYU_PATH)
    message(STATUS "Found include-what-you-use in ${IWYU_PATH}")
#   set(CMAKE_CXX_INCLUDE_WHAT_YOU_USE 
#     "include-what-you-use;-Xiwyu;--mapping_file=${CMAKE_SOURCE_DIR}/build/iwyu.imp")
endif()

add_compile_definitions(
  BOOST_ALL_NO_LIB # Be explicit about what we link. No autolinking
  BOOST_TEST_TOOLS_DEBUGGABLE
  BOOST_THREAD_VERSION=5
  BOOST_SCOPE_EXIT_CONFIG_USE_LAMBDAS # BOOST_SCOPE_EXIT bodies are lambdas
  # Boost.STLInterfaces switches inline namespace from v2 (CRTP) to v3 (deduced
  # this) in C++23, which changes the template parameter list used by fsdb and
  # daily.
  BOOST_STL_INTERFACES_DISABLE_DEDUCED_THIS
  $<$<CONFIG:Debug>:BOOST_ENABLE_ASSERT_HANDLER> # Enabled asserts in debug
                                                 # builds
  $<$<CONFIG:RelWithDebInfo>:BOOST_ENABLE_ASSERT_HANDLER> # Enabled asserts in
                                                          # release builds
  $<$<BOOL:${WIN32}>:_WIN32_WINNT=0x0A00>
  # Stops windows.h defining min and max macros, which break std::min and
  # std::max.
  $<$<BOOL:${WIN32}>:NOMINMAX>)

option(FISSION_DISABLE_SANITIZERS OFF)
option(FISSION_BUILD_WX "Build the wxWidgets application, fission-wx" ON)
if(NOT FISSION_DISABLE_SANITIZERS)
  # Only add sanitizers for C and CXX, and only in Debug mode
  add_compile_options(
    $<$<AND:$<CONFIG:Debug>,$<OR:$<COMPILE_LANGUAGE:C>,$<COMPILE_LANGUAGE:CXX>>>:-fsanitize=address>
  )

  add_link_options(
    $<$<AND:$<CONFIG:Debug>,$<OR:$<COMPILE_LANGUAGE:C>,$<COMPILE_LANGUAGE:CXX>>>:-fsanitize=address>
  )
endif()

# Warnings for this repository's code. Targets of dependencies fetched with
# SYSTEM have the SYSTEM property, which keeps the warnings off them wherever
# they're fetched. MSVC warns about reading an uninitialised variable (C4700)
# by default. GCC's -Wmaybe-uninitialized is left out because its results
# depend on optimisation and include false positives.
set(FISSION_OWN_CODE "$<NOT:$<BOOL:$<TARGET_PROPERTY:SYSTEM>>>")
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang"
   AND NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT MATCHES "MSVC")
  add_compile_options(
    "$<${FISSION_OWN_CODE}:-Wuninitialized;-Wsometimes-uninitialized;-Wconditional-uninitialized>")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  add_compile_options("$<${FISSION_OWN_CODE}:-Wuninitialized>")
endif()

# Xcode doesn't generate symbols by default if -g isn't on the command line.
if(CMAKE_GENERATOR STREQUAL Xcode)
  add_compile_options($<$<CONFIG:Debug>:-g>)
  add_compile_options($<$<CONFIG:RelWithDebInfo>:-g>)
endif()

# Handle both msvc and clang-cl
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT MATCHES "MSVC")
  add_compile_options(/EHsc)
endif()

# Drop unused functions/data and strip local symbols in Release builds.
if(APPLE)
  add_link_options("$<$<CONFIG:Release>:LINKER:-dead_strip,-x>")
elseif(MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
  add_link_options("$<$<CONFIG:Release>:LINKER:/OPT:REF,/OPT:ICF>")
elseif(NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT MATCHES "MSVC")
  add_compile_options(
    "$<$<AND:$<CONFIG:Release>,$<OR:$<COMPILE_LANGUAGE:C>,$<COMPILE_LANGUAGE:CXX>>>:-ffunction-sections;-fdata-sections>"
  )
  add_link_options("$<$<CONFIG:Release>:LINKER:--gc-sections,-s>")
endif()

# Enable ccache if available
# Only search for ccache if the user hasn't already defined a launcher
if(NOT CMAKE_C_COMPILER_LAUNCHER AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
  find_program(CCACHE_PROGRAM ccache)
  if(CCACHE_PROGRAM)
    message(STATUS "Found ccache in ${CCACHE_PROGRAM}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    set(ENV{CCACHE_SLOPPINESS} "pch_defines,time_macros")
  endif()
endif()

# This used to be to turn on debug iterators on gcc.
include(CheckIncludeFileCXX)
check_include_file_cxx("bits/stdc++.h" IS_LIBSTDCXX)

# -----------------------------------------------------------------------------
# External dependencies. Declared here with OVERRIDE_FIND_PACKAGE and populated
# on demand when subprojects call find_package().
include(FetchContent)

set(FISSION_BOOST_VERSION 1.92.0)
# Boost.Locale isn't used, and its CMakeLists fails to configure with newer
# CMake: it gives source_group(TREE include/boost/locale) the file
# include/boost/locale.hpp, which isn't under it. Fixed upstream for 1.93.
if(FISSION_BOOST_VERSION VERSION_GREATER_EQUAL 1.93)
  message(AUTHOR_WARNING
    "Boost.Locale configures with newer CMake as of Boost 1.93, so "
    "BOOST_EXCLUDE_LIBRARIES locale can be removed.")
endif()
set(BOOST_EXCLUDE_LIBRARIES locale cobalt)
FetchContent_Declare(
  Boost
  SYSTEM
  OVERRIDE_FIND_PACKAGE
  EXCLUDE_FROM_ALL
  URL https://github.com/boostorg/boost/releases/download/boost-${FISSION_BOOST_VERSION}/boost-${FISSION_BOOST_VERSION}-cmake.tar.xz
  URL_HASH MD5=542f895860ceb7a99c9aa4d02f6073c8
  DOWNLOAD_EXTRACT_TIMESTAMP True)

set(BENCHMARK_ENABLE_TESTING
    OFF
    CACHE BOOL "" FORCE)
FetchContent_Declare(
  benchmark
  SYSTEM
  OVERRIDE_FIND_PACKAGE
  EXCLUDE_FROM_ALL
  URL https://github.com/google/benchmark/archive/refs/tags/v1.10.0.tar.gz
  URL_HASH MD5=046d7d6b9a11db09693af9ea2a8c7a82
  USES_TERMINAL_DOWNLOAD TRUE)

set(ABSL_ENABLE_INSTALL ON)
set(ABSL_PROPAGATE_CXX_STD ON)
FetchContent_Declare(
  absl
  SYSTEM
  OVERRIDE_FIND_PACKAGE
  EXCLUDE_FROM_ALL
  GIT_REPOSITORY https://github.com/abseil/abseil-cpp.git
  GIT_TAG 20260817.0)

# General purpose utilities, from their own repository. To work on daily and
# Fission together, set FETCHCONTENT_SOURCE_DIR_DAILY to a local copy.
FetchContent_Declare(
  daily
  OVERRIDE_FIND_PACKAGE
  EXCLUDE_FROM_ALL
  GIT_REPOSITORY https://github.com/cdglove/daily.git
  GIT_TAG 55fdb52c8233036a4e31d10265d7d5f0f80a0206)

include(build/wxwidgets.cmake)
FetchContent_Declare(
  wxWidgets
  SYSTEM
  OVERRIDE_FIND_PACKAGE
  EXCLUDE_FROM_ALL
  URL https://github.com/wxWidgets/wxWidgets/releases/download/v3.4.0/wxWidgets-3.4.0.tar.bz2
  URL_HASH SHA256=e23668b201f7be4379db70006e307414657a1739300c3720f5915947533031f9
  USES_TERMINAL_DOWNLOAD TRUE)

# -----------------------------------------------------------------------------
enable_testing()
add_subdirectory(projects/fission-common)
if(WIN32)
  add_subdirectory(projects/ntfs)
endif()
add_subdirectory(projects/fsdb)
add_subdirectory(projects/fission-daemon)
add_subdirectory(projects/fission-ui-common)
if(FISSION_BUILD_WX)
  add_subdirectory(projects/fission-wx)
endif()
if(APPLE)
  add_subdirectory(projects/fission-macos)
elseif(WIN32)
  add_subdirectory(projects/fission-win32)
elseif(UNIX)
  add_subdirectory(projects/fission-gtk)
endif()
add_subdirectory(projects/fission-cli)
add_subdirectory(projects/utilities)

if(WIN32 AND TARGET Boost::asio)
  get_target_property(BOOST_ASIO_TARGET Boost::asio ALIASED_TARGET)
  target_link_libraries(${BOOST_ASIO_TARGET} INTERFACE ws2_32 mswsock)
endif()

if(MINGW AND TARGET absl::time_zone)
  # cctz opens zoneinfo files with O_NONBLOCK, which MinGW doesn't define.
  # Windows has no non-blocking file opens, so it has no effect anyway.
  get_target_property(ABSL_TIME_ZONE_TARGET absl::time_zone ALIASED_TARGET)
  target_compile_definitions(${ABSL_TIME_ZONE_TARGET} PRIVATE O_NONBLOCK=0)
endif()
