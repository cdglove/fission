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

project(fission-ui-common LANGUAGES CXX)

if(APPLE)
  enable_language(OBJCXX)
endif()

find_package(Boost REQUIRED filesystem iostreams serialization thread)
find_package(absl REQUIRED)
find_package(daily REQUIRED)

# UI framework independent logic shared by all fission front ends. Anything
# that needs to call back into the UI does so through provider functions that
# are declared here but defined by the integrating application.
set(PUBLIC_HEADERS
  include/fission/ui/AppSettings.hpp
  include/fission/ui/DatabaseOperator.hpp
  include/fission/ui/DatabaseUpdater.hpp
  include/fission/ui/FissionSession.hpp
  include/fission/ui/Formatting.hpp
  include/fission/ui/GlobalHotkey.hpp
  include/fission/ui/Hotkey.hpp
  include/fission/ui/IndexSettings.hpp
  include/fission/ui/LogWindowSink.hpp
  include/fission/ui/MemoryCategory.hpp
  include/fission/ui/PostExecutor.hpp
  include/fission/ui/ProcessMemory.hpp
  include/fission/ui/RecordListColumns.hpp
  include/fission/ui/RecordListState.hpp
  include/fission/ui/RecordViewCache.hpp
  include/fission/ui/SessionLog.hpp
  include/fission/ui/StatusFormatting.hpp
  include/fission/ui/TrayIcon.hpp
  include/fission/ui/Utility.hpp
  include/fission/ui/VolumeInformation.hpp
)

add_library(fission-ui-common)

target_sources(fission-ui-common
  PRIVATE
    src/DatabaseUpdater.cpp
    src/FissionSession.cpp
    src/Formatting.cpp
    src/Hotkey.cpp
    src/IndexSettings.cpp
    src/LogWindowSink.cpp
    src/RecordListColumns.cpp
    src/RecordListState.cpp
    src/RecordViewCache.cpp
    src/StatusFormatting.cpp
    $<$<BOOL:${APPLE}>:src/darwin/Formatting.mm>
    $<$<BOOL:${WIN32}>:src/win32/Formatting.cpp>
    $<$<AND:$<BOOL:${UNIX}>,$<NOT:$<BOOL:${APPLE}>>>:src/posix/Formatting.cpp>
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES ${PUBLIC_HEADERS}
)

if(APPLE)
  set_source_files_properties(
    src/darwin/Formatting.mm
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()

target_compile_features(fission-ui-common PUBLIC cxx_std_23)

target_link_libraries(
  fission-ui-common
  PUBLIC daily::memory
         daily::utility
         fission-daemon-ippc
         fsdb::database
         fsdb::synchronised
         fsdb::collector
         Boost::circular_buffer
         Boost::describe
         Boost::filesystem
         Boost::mp11
         Boost::thread
         absl::log_entry
         absl::log_sink
  PRIVATE absl::log
          absl::log_sink_registry)

if(APPLE)
  find_library(FW_FOUNDATION Foundation REQUIRED)
  target_link_libraries(fission-ui-common PRIVATE ${FW_FOUNDATION})
endif()

# Concrete implementations of the backend (DatabaseOperator, daemon client,
# volume discovery, settings store, session logging). Kept separate from
# fission-ui-common so tests can link fakes in their place.
add_library(fission-ui-backend)

target_sources(fission-ui-backend
  PRIVATE
    src/DaemonClient.cpp
    src/DaemonClient.hpp
    src/DatabaseOperator.cpp
    src/ProcessMemory.cpp
    src/SessionLog.cpp
    src/VolumeInformation.cpp
    $<$<BOOL:${APPLE}>:src/darwin/AppSettings.mm>
    $<$<BOOL:${APPLE}>:src/darwin/DefaultDatabasePath.mm>
    $<$<BOOL:${APPLE}>:src/darwin/GlobalHotkey.mm>
    $<$<BOOL:${APPLE}>:src/darwin/TrayIcon.mm>
    $<$<BOOL:${APPLE}>:src/darwin/VolumeInformation.mm>
    $<$<BOOL:${APPLE}>:src/darwin/VolumeInformationNSFileManager.hpp>
    $<$<BOOL:${WIN32}>:src/win32/AppSettings.cpp>
    $<$<BOOL:${WIN32}>:src/win32/GlobalHotkey.cpp>
    $<$<BOOL:${WIN32}>:src/win32/TrayIcon.cpp>
    $<$<AND:$<BOOL:${UNIX}>,$<NOT:$<BOOL:${APPLE}>>>:src/posix/AppSettings.cpp>
    $<$<AND:$<BOOL:${UNIX}>,$<NOT:$<BOOL:${APPLE}>>>:src/posix/GlobalHotkey.cpp>
    $<$<AND:$<BOOL:${UNIX}>,$<NOT:$<BOOL:${APPLE}>>>:src/posix/TrayIcon.cpp>
)

if(APPLE)
  set_source_files_properties(
    src/darwin/AppSettings.mm
    src/darwin/DefaultDatabasePath.mm
    src/darwin/GlobalHotkey.mm
    src/darwin/TrayIcon.mm
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()

target_compile_features(fission-ui-backend PUBLIC cxx_std_23)

target_link_libraries(
  fission-ui-backend
  PUBLIC fission-ui-common
  PRIVATE fission-daemon-ippc
          fission_logging
          fsdb::collector
          Boost::iostreams
          Boost::scope_exit
          Boost::serialization
          absl::log
          absl::log_globals
          absl::log_initialize
          absl::log_sink_registry)

if(APPLE)
  find_library(FW_CARBON Carbon REQUIRED)
  find_library(FW_COCOA Cocoa REQUIRED)
  target_link_libraries(
    fission-ui-backend PRIVATE ${FW_FOUNDATION} ${FW_CARBON} ${FW_COCOA})
endif()

if(UNIX AND NOT APPLE)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(GIO REQUIRED IMPORTED_TARGET gio-2.0 gio-unix-2.0)
  target_link_libraries(
    fission-ui-backend PRIVATE PkgConfig::GIO ${CMAKE_DL_LIBS})
endif()

if(WIN32)
  target_link_libraries(fission-ui-backend PRIVATE advapi32 shell32 ole32)
endif()

if(WIN32 AND NOT MINGW)
  # The Cloud Files API, which confirms which folders cloud providers manage.
  # MinGW-w64 doesn't ship cfapi.h or libcldapi.a.
  target_link_libraries(fission-ui-backend PRIVATE CldApi)
  target_compile_definitions(fission-ui-backend PRIVATE FISSION_HAVE_CFAPI=1)
endif()

target_compile_definitions(
  fission-ui-backend
  PRIVATE _CRT_SECURE_NO_DEPRECATE BOOST_SCOPE_EXIT_CONFIG_USE_LAMBDAS
          $<$<BOOL:${WIN32}>:_WIN32_WINNT=0x0A00>)

add_subdirectory(test)
