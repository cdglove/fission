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

project(fsdb LANGUAGES CXX)

if(APPLE)
  enable_language(OBJCXX)
endif()

# Collector Library. We intentionally compile all collectors that apply to
# a specific platform to make sure they all continue to compile, then we only
# link in the selected on at the end. 
set(COLLECTOR_IMPLS std boost)
if(UNIX)
  list(APPEND COLLECTOR_IMPLS fts Opendir)
endif()
if(APPLE)
  list(APPEND COLLECTOR_IMPLS Foundation CoreFoundation getattrlistbulk)
endif()
if(WIN32)
  list(APPEND COLLECTOR_IMPLS win32)
endif()

if(COLLECTOR_IMPLS)
  list(JOIN COLLECTOR_IMPLS ", " COLLECTOR_IMPLS_STR)
  set(FSDB_COLLECTOR_IMPLEMENTATION_DOC_BASE
      "Collector implementation to use (${COLLECTOR_IMPLS_STR})."
  )
else()
  set(FSDB_COLLECTOR_IMPLEMENTATION_DOC_BASE "Collector implementation to use")
endif()

if(APPLE)
  set(FSDB_COLLECTOR_IMPLEMENTATION_DEFAULT getattrlistbulk)
 elseif(UNIX)
  set(FSDB_COLLECTOR_IMPLEMENTATION_DEFAULT Opendir)
 elseif(WIN32)
  set(FSDB_COLLECTOR_IMPLEMENTATION_DEFAULT win32)
else()
  set(FSDB_COLLECTOR_IMPLEMENTATION_DEFAULT std)
endif()

set(FSDB_COLLECTOR_IMPLEMENTATION_DOC
    "${FSDB_COLLECTOR_IMPLEMENTATION_DOC_BASE} Default: ${FSDB_COLLECTOR_IMPLEMENTATION_DEFAULT}")

set(FSDB_COLLECTOR_IMPLEMENTATION
    "${FSDB_COLLECTOR_IMPLEMENTATION_DEFAULT}"
    CACHE STRING "${FSDB_COLLECTOR_IMPLEMENTATION_DOC}")
    
find_package(Boost REQUIRED filesystem)
find_package(absl REQUIRED)
find_package(daily REQUIRED)

set(PUBLIC_HEADERS
  include/fsdb/Algorithm.hpp
  include/fsdb/BulkRecordAdder.hpp
  include/fsdb/Config.hpp
  include/fsdb/Database.hpp
  include/fsdb/Exception.hpp
  include/fsdb/HandleMap.hpp
  include/fsdb/NameMap.hpp
  include/fsdb/Ordinal.hpp
  include/fsdb/Path.hpp
  include/fsdb/PathStat.hpp
  include/fsdb/Record.hpp
  include/fsdb/RecordAttribute.hpp
  include/fsdb/RecordMatch.hpp
  include/fsdb/SortRecords.hpp
  include/fsdb/View.hpp
  include/fsdb/detail/CaseFold.hpp
  include/fsdb/detail/Executor.hpp
  include/fsdb/detail/NamePool.hpp
  include/fsdb/detail/Table.hpp
)
set(PRIVATE_HEADERS
  src/darwin/CfRef.hpp
  src/ZeroInitAllocator.hpp
  $<$<BOOL:${APPLE}>:src/darwin/DatalessMaterialization.hpp>
  $<$<BOOL:${APPLE}>:src/darwin/Time.hpp>
  $<$<BOOL:${WIN32}>:src/win32/Time.hpp>
  $<$<BOOL:${WIN32}>:src/win32/RecordCollectorMft.hpp>
)

# Database Library
add_library(fsdb_database)
add_library(fsdb::database ALIAS fsdb_database)

target_sources(fsdb_database
  PRIVATE
    src/Access.hpp
    src/Algorithm.cpp
    src/BulkRecordAdder.cpp
    src/Database.cpp
    src/OrdinalOrder.hpp
    src/Ordinals.cpp
    src/Path.cpp
    src/PathSort.cpp
    src/PathSort.hpp
    src/PathString.hpp
    src/Record.cpp
    src/RecordCompare.hpp
    src/RecordCompare.inl
    src/RecordKeys.hpp
    src/RecordObserver.hpp
    src/Rows.hpp
    src/SortRecords.cpp
    src/NamePool.cpp
    src/Table.cpp
    src/View.cpp
    ${PRIVATE_HEADERS}
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES ${PUBLIC_HEADERS}
)

target_include_directories(fsdb_database
  PRIVATE 
    "${CMAKE_CURRENT_LIST_DIR}/src" 
)

target_compile_features(fsdb_database PUBLIC cxx_std_23)

target_link_libraries(fsdb_database
  PUBLIC 
    Boost::describe
    Boost::mpl
    Boost::stl_interfaces 
    daily::container
    daily::utility
    Boost::filesystem 
  PRIVATE 
    absl::log 
    Boost::container_hash
    Boost::nowide
    Boost::regex
    Boost::unordered
    daily::algorithm
)

# Saving and loading a Database with Boost.Serialization's binary archives.
# Separate from the database library so that using a Database doesn't need
# Boost.Serialization, which brings in Boost.Thread among others.
add_library(fsdb_serialisation)
add_library(fsdb::serialisation ALIAS fsdb_serialisation)

target_sources(fsdb_serialisation
  PRIVATE
    src/Serialisation.cpp
)

target_include_directories(fsdb_serialisation
  PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/src"
)

target_compile_features(fsdb_serialisation PUBLIC cxx_std_23)

target_link_libraries(fsdb_serialisation
  PUBLIC
    fsdb::database
    Boost::serialization
  PRIVATE
    daily::container
    daily::utility
)

# A Database shared between threads. Separate from the database library so
# that using a Database on one thread doesn't need Boost.Thread.
find_package(Boost REQUIRED thread)
add_library(fsdb_synchronised INTERFACE)
add_library(fsdb::synchronised ALIAS fsdb_synchronised)

target_sources(fsdb_synchronised
  INTERFACE
    FILE_SET HEADERS
    BASE_DIRS include
    FILES include/fsdb/SynchronisedDatabase.hpp
)

target_link_libraries(fsdb_synchronised
  INTERFACE
    fsdb::database
    daily::synchronisation
    Boost::thread
)

foreach(IMPL ${COLLECTOR_IMPLS})
  if(IMPL STREQUAL "fts")
    set(IMPL_SRC src/posix/RecordCollectorFts.cpp)
  elseif(IMPL STREQUAL "Opendir")
    set(IMPL_SRC src/posix/RecordCollectorOpendir.cpp)
  elseif(IMPL STREQUAL "Foundation")
    set(IMPL_SRC src/darwin/RecordCollectorFoundation.mm)
  elseif(IMPL STREQUAL "CoreFoundation")
    set(IMPL_SRC src/darwin/RecordCollectorCoreFoundation.cpp)
  elseif(IMPL STREQUAL "getattrlistbulk")
    set(IMPL_SRC src/darwin/RecordCollectorGetattrlistbulk.cpp)
  elseif(IMPL STREQUAL "boost")
    set(IMPL_SRC src/boost/RecordCollectorBoostFilesystem.cpp)
  elseif(IMPL STREQUAL "std")
    set(IMPL_SRC src/std/RecordCollectorStdFilesystem.cpp)
  elseif(IMPL STREQUAL "win32")
    set(IMPL_SRC src/win32/RecordCollectorWin32.cpp)
  endif()

  add_library(fsdb_collector_impl_${IMPL} OBJECT ${IMPL_SRC})
  target_link_libraries(fsdb_collector_impl_${IMPL}
    PUBLIC 
      fsdb::database
      Boost::stl_interfaces
      Boost::container
      Boost::filesystem
      $<$<BOOL:${WIN32}>:ntfs>
    PRIVATE 
      absl::log
      Boost::nowide
  )
  
  target_include_directories(
      fsdb_collector_impl_${IMPL}
    PRIVATE 
      "${CMAKE_CURRENT_LIST_DIR}/src"
  )
  
  target_compile_features(fsdb_collector_impl_${IMPL} PUBLIC cxx_std_23)
endforeach()

if(APPLE)
  find_library(FW_FOUNDATION Foundation)
  if(NOT FW_FOUNDATION)
    message(FATAL_ERROR "Foundation not found")
  endif()
  if(TARGET fsdb_collector_impl_Foundation)
    target_link_libraries(fsdb_collector_impl_Foundation PUBLIC ${FW_FOUNDATION})
  endif()
endif()

add_library(fsdb_collector)
add_library(fsdb::collector ALIAS fsdb_collector)

# Ensure all implementations are compiled
foreach(IMPL ${COLLECTOR_IMPLS})
  add_dependencies(fsdb_collector fsdb_collector_impl_${IMPL})
endforeach()

# Link only the selected implementation
if(TARGET fsdb_collector_impl_${FSDB_COLLECTOR_IMPLEMENTATION})
  target_sources(fsdb_collector
    PRIVATE
      $<TARGET_OBJECTS:fsdb_collector_impl_${FSDB_COLLECTOR_IMPLEMENTATION}>
  )
endif()

target_sources(fsdb_collector
  PUBLIC
    include/fsdb/RecordCollector.hpp
  PRIVATE
    ${PRIVATE_HEADERS}
    src/RecordCollector.cpp
    $<$<BOOL:${APPLE}>:src/darwin/PathStatCoreFoundation.cpp>
    $<$<BOOL:${WIN32}>:src/win32/PathStatWin32.cpp>
    $<$<BOOL:${WIN32}>:src/win32/RecordCollectorMft.cpp>
    $<$<AND:$<NOT:$<BOOL:${APPLE}>>,$<NOT:$<BOOL:${WIN32}>>>:src/posix/PathStatPosix.cpp>
)

target_include_directories(
    fsdb_collector
  PRIVATE 
    "${CMAKE_CURRENT_LIST_DIR}/src")

target_compile_features(fsdb_collector PUBLIC cxx_std_23)

target_link_libraries(
    fsdb_collector
  PUBLIC 
    fsdb::database 
    Boost::stl_interfaces
    Boost::filesystem
    $<$<BOOL:${APPLE}>:${FW_FOUNDATION}>
    $<$<BOOL:${WIN32}>:ntfs>
  PRIVATE
    absl::log
    Boost::container
    Boost::nowide
)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(test)
endif()