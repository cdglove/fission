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
find_package(Boost REQUIRED unit_test_framework)

# Links fission-ui-common only. FakeDatabaseOperator.cpp stands in for
# fission-ui-backend, and the tests define the provider functions.
add_executable(
  test-fission-ui-common
  FakeDatabaseOperator.cpp
  FakeDatabaseOperator.hpp
  TestDatabase.hpp
  TestLogSink.hpp
  TestPrinters.hpp
  test-fission-ui-common.cpp
  test-fission-ui-DatabaseUpdater.cpp
  test-fission-ui-FissionSession.cpp
  test-fission-ui-Hotkey.cpp
  test-fission-ui-IndexSettings.cpp
  test-fission-ui-RecordListColumns.cpp
  test-fission-ui-RecordViewCache.cpp)

target_link_libraries(
  test-fission-ui-common
  PUBLIC fission-ui-common
         Boost::unit_test_framework
         absl::log
         absl::log_entry
         absl::log_globals
         absl::log_initialize
         absl::log_sink
         absl::log_sink_registry
         fission_boost_assert_handler)

add_test(NAME test-fission-ui-common COMMAND test-fission-ui-common)
