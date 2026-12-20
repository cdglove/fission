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

project(
  fission-daemon
  LANGUAGES C CXX
  VERSION "0.1.0")

if(APPLE)
  enable_language(OBJCXX)
endif()

find_package(
  Boost
  REQUIRED
  asio
  filesystem
  iostreams
  serialization
  thread
  unit_test_framework
  unordered)
find_package(absl REQUIRED)
find_package(daily REQUIRED)

add_library(fission-daemon-ippc STATIC)

target_sources(fission-daemon-ippc
  PRIVATE
    src/DatabaseFile.cpp
    src/Protocol.cpp
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
      include/fission_daemon/DatabaseFile.hpp
      include/fission_daemon/Protocol.hpp
      include/fission_daemon/FsChangeReader.hpp
)

target_compile_features(fission-daemon-ippc PUBLIC cxx_std_23)

target_link_libraries(
  fission-daemon-ippc
  PUBLIC Boost::asio
         Boost::filesystem
         Boost::iostreams
         Boost::serialization
         daily::utility
  PRIVATE fsdb::database
          fsdb::serialisation)

# Scripts to register the daemon as a service and control it. They're
# installed into service/ under the daemon's directory, and find it there.
set(FISSIONDAEMON_SERVICE_NAME "Fission Daemon")
set(SERVICE_SCRIPTS create_service delete_service restart_service stop_service)
if(WIN32)
  configure_file(config/Config.hpp.in include/fission_daemon/Config.hpp)
  file(READ config/windows/get_bat_admin.txt FISSIONDAEMON_SHOW_ADMIN_PROMPT)
  set(SERVICE_CONFIG_DIR config/windows)
  set(SERVICE_SCRIPT_EXTENSION .bat)
elseif(APPLE)
  set(FISSIONDAEMON_LAUNCHD_LABEL
      "com.cdglove.fission.daemon"
      CACHE STRING "launchd label of the daemon")
  set(SERVICE_CONFIG_DIR config/darwin)
  set(SERVICE_SCRIPT_EXTENSION .sh)
  configure_file(config/darwin/fission-daemon.plist.in
                 "service/${FISSIONDAEMON_LAUNCHD_LABEL}.plist" @ONLY)
  set(SERVICE_DEFINITION
      "${PROJECT_BINARY_DIR}/service/${FISSIONDAEMON_LAUNCHD_LABEL}.plist")
else()
  set(FISSIONDAEMON_SYSTEMD_UNIT "fission-daemon.service")
  set(SERVICE_CONFIG_DIR config/linux)
  set(SERVICE_SCRIPT_EXTENSION .sh)
  configure_file(config/linux/fission-daemon.service.in
                 "service/${FISSIONDAEMON_SYSTEMD_UNIT}" @ONLY)
  set(SERVICE_DEFINITION "${PROJECT_BINARY_DIR}/service/${FISSIONDAEMON_SYSTEMD_UNIT}")
endif()

set(SERVICE_SCRIPT_FILES "")
foreach(SCRIPT ${SERVICE_SCRIPTS})
  set(SCRIPT_FILE "${PROJECT_BINARY_DIR}/service/${SCRIPT}${SERVICE_SCRIPT_EXTENSION}")
  configure_file(
    "${SERVICE_CONFIG_DIR}/${SCRIPT}${SERVICE_SCRIPT_EXTENSION}.in"
    "${SCRIPT_FILE}"
    @ONLY
    FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ
                     GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
  list(APPEND SERVICE_SCRIPT_FILES "${SCRIPT_FILE}")
endforeach()

add_executable(fission-daemon)

target_sources(fission-daemon
  PRIVATE
    src/Main.cpp
    src/EventPage.hpp
    src/FsReaderServer.cpp
    src/FsReaderServer.hpp
    src/FsReaderServiceImpl.cpp
    src/FsReaderServiceImpl.hpp
    $<$<BOOL:${APPLE}>:src/darwin/FsChangeReader.cpp>
    $<$<BOOL:${WIN32}>:src/win32/FsChangeReader.cpp>
    $<$<BOOL:${LINUX}>:src/linux/FsChangeReader.cpp>
    $<$<AND:$<NOT:$<BOOL:${APPLE}>>,$<NOT:$<BOOL:${WIN32}>>,$<NOT:$<BOOL:${LINUX}>>>:src/generic/FsChangeReader.cpp>
    $<$<BOOL:${WIN32}>:src/win32/SocketSecurity.cpp>
    $<$<BOOL:${WIN32}>:src/win32/SocketSecurity.hpp>
    $<$<BOOL:${WIN32}>:src/win32/WindowsService.cpp>
    $<$<BOOL:${WIN32}>:src/win32/WindowsService.hpp>
)

target_include_directories(fission-daemon PRIVATE src "${PROJECT_BINARY_DIR}/include")

target_compile_features(fission-daemon PUBLIC cxx_std_23)

if(APPLE)
  find_library(FW_CORE_SERVICES CoreServices)
  if(NOT FW_CORE_SERVICES)
    message(FATAL_ERROR "CoreServices not found")
  endif()
endif()

target_link_libraries(
  fission-daemon
  PRIVATE fission-daemon-ippc
          Boost::filesystem
          Boost::iostreams
          Boost::serialization
          Boost::thread
          Boost::unordered
          fsdb::database
          fsdb::collector
          $<$<BOOL:${APPLE}>:${FW_CORE_SERVICES}>
          $<$<BOOL:${WIN32}>:ntfs>
          $<$<BOOL:${WIN32}>:advapi32>
          absl::flags
          absl::flags_parse
          absl::flags_reflection
          # WHOLE_ARCHIVE to prevent stripping
          $<LINK_LIBRARY:WHOLE_ARCHIVE,absl::log_flags>
          absl::log
          absl::log_globals
          absl::log_initialize
          absl::log_sink_registry
          fission_logging
          fission_boost_assert_handler)

add_executable(
  test-fission-daemon
  test/test-fission-daemon.cpp
  src/FsReaderServer.cpp
  src/FsReaderServiceImpl.cpp
  $<$<BOOL:${APPLE}>:src/darwin/FsChangeReader.cpp>
  $<$<BOOL:${WIN32}>:src/win32/FsChangeReader.cpp>
  $<$<BOOL:${LINUX}>:src/linux/FsChangeReader.cpp>
  $<$<AND:$<NOT:$<BOOL:${APPLE}>>,$<NOT:$<BOOL:${WIN32}>>,$<NOT:$<BOOL:${LINUX}>>>:src/generic/FsChangeReader.cpp>
  $<$<BOOL:${WIN32}>:src/win32/SocketSecurity.cpp>)

target_include_directories(test-fission-daemon PRIVATE src)
target_compile_features(test-fission-daemon PUBLIC cxx_std_23)

target_link_libraries(
  test-fission-daemon
  PRIVATE fission-daemon-ippc
          Boost::filesystem
          Boost::iostreams
          Boost::serialization
          Boost::thread
          Boost::unordered
          Boost::unit_test_framework
          fsdb::database
          fsdb::collector
          $<$<BOOL:${APPLE}>:${FW_CORE_SERVICES}>
          $<$<BOOL:${WIN32}>:ntfs>
          $<$<BOOL:${WIN32}>:advapi32>
          absl::flags
          absl::log
          absl::log_globals
          absl::log_initialize
          fission_boost_assert_handler)

add_test(NAME test-fission-daemon COMMAND test-fission-daemon)

install(TARGETS fission-daemon DESTINATION .)
install(PROGRAMS ${SERVICE_SCRIPT_FILES} DESTINATION service)
if(SERVICE_DEFINITION)
  install(FILES "${SERVICE_DEFINITION}" DESTINATION service)
endif()
