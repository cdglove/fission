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
find_package(
  Boost
  REQUIRED
  unit_test_framework
  filesystem
  serialization
  thread)

set(SOURCES
    test-fsdb-Algorithm.cpp
    test-fsdb-BulkRecordAdder.cpp
    test-fsdb-Columns.cpp
    test-fsdb-Database.cpp
    test-fsdb-FindRecords.cpp
    test-fsdb-Ordinal.cpp
    test-fsdb-Path.cpp
    test-fsdb-PathStat.cpp
    test-fsdb-RecordCollector.cpp
    test-fsdb-RecordComparison.cpp
    test-fsdb-RecordObserver.cpp
    test-fsdb-Record.cpp
    test-fsdb-SortRecords.cpp
    test-fsdb-SynchronisedDatabase.cpp
    test-fsdb-NamePool.cpp
    test-fsdb-StableIds.cpp
    test-fsdb-Table.cpp
    test-fsdb-SizeComputation.cpp
    test-fsdb-View.cpp
    $<$<BOOL:${WIN32}>:test-fsdb-Ntfs.cpp>
    )

add_executable(test-fsdb ${SOURCES})

target_link_libraries(
  test-fsdb
  PUBLIC fsdb::database
         fsdb::collector
         fsdb::serialisation
         fsdb::synchronised
         Boost::unit_test_framework
         Boost::filesystem
         Boost::serialization
         Boost::thread
         fission_boost_assert_handler)

target_include_directories(test-fsdb PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

add_test(NAME test-fsdb COMMAND test-fsdb)

# Builds against the database library alone, which shouldn't need
# Boost.Thread, so that a dependency on it shows up here.
add_executable(fsdb-database-only database-only.cpp)
target_link_libraries(fsdb-database-only PRIVATE fsdb::database fission_boost_assert_handler)
get_target_property(FSDB_DATABASE_LINKS fsdb_database LINK_LIBRARIES)
if("Boost::thread" IN_LIST FSDB_DATABASE_LINKS)
  message(FATAL_ERROR "fsdb::database shouldn't need Boost.Thread; that's for fsdb::synchronised.")
endif()
if("Boost::serialization" IN_LIST FSDB_DATABASE_LINKS)
  message(FATAL_ERROR "fsdb::database shouldn't need Boost.Serialization; that's for fsdb::serialisation.")
endif()

option(FSDB_BUILD_BENCHMARKS "Build and run benchmarks" ON)
if(FSDB_BUILD_BENCHMARKS)
  find_package(benchmark REQUIRED)
  add_executable(bench-fsdb bench-fsdb-Database.cpp)
  target_link_libraries(bench-fsdb PUBLIC fsdb::database benchmark
                                          fission_boost_assert_handler)
  target_include_directories(bench-fsdb PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
  # add_test(NAME bench-fsdb COMMAND bench-fsdb)

  # Compares parallel sort implementations on RecordRefs.
  find_package(Boost REQUIRED sort thread)
  add_executable(bench-fsdb-sort bench-fsdb-Sort.cpp)
  target_link_libraries(bench-fsdb-sort
                        PUBLIC fsdb::database daily::algorithm benchmark
                               Boost::sort Boost::thread
                               fission_boost_assert_handler)
  target_include_directories(bench-fsdb-sort
                             PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

  add_executable(bench-fsdb-segmented-sort bench-fsdb-SegmentedSort.cpp)
  target_link_libraries(bench-fsdb-segmented-sort
                        PUBLIC fsdb::database daily::algorithm benchmark
                               Boost::thread fission_boost_assert_handler)
  target_include_directories(bench-fsdb-segmented-sort
                             PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

  # What SynchronisedDatabase's locks cost.
  add_executable(bench-fsdb-locks bench-fsdb-Locks.cpp)
  target_link_libraries(bench-fsdb-locks
                        PRIVATE fsdb::synchronised benchmark
                                fission_boost_assert_handler)

  add_executable(bench-fsdb-ordinal-container bench-fsdb-OrdinalContainer.cpp
                                              AllocationTracker.cpp)
  target_link_libraries(bench-fsdb-ordinal-container
                        PUBLIC fsdb::database benchmark absl::btree
                               fission_boost_assert_handler)
  target_include_directories(bench-fsdb-ordinal-container
                             PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
endif()
