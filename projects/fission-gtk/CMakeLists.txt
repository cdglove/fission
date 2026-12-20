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

project(fission-gtk LANGUAGES CXX)

find_package(Boost REQUIRED iostreams serialization)
find_package(absl REQUIRED)
find_package(daily REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4)

set(HEADERS
  src/Application.hpp
  src/ArrangeColumnsDialog.hpp
  src/GlobalHotkey.hpp
  src/MainWindow.hpp
  src/OptionsDialog.hpp
  src/RecordListView.hpp
  src/TrayIcon.hpp
)

set(SOURCES
  src/Application.cpp
  src/ArrangeColumnsDialog.cpp
  src/GlobalHotkey.cpp
  src/MainWindow.cpp
  src/OptionsDialog.cpp
  src/RecordListView.cpp
  src/TrayIcon.cpp
  src/main.cpp
)

add_executable(fission ${SOURCES} ${HEADERS})

target_compile_features(fission PUBLIC cxx_std_23)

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
         PkgConfig::GTK4
         ${CMAKE_DL_LIBS})

include(GNUInstallDirs)
set(APP_ICON_DIR "${CMAKE_SOURCE_DIR}/projects/fission-ui-common/assets/icons/app")
foreach(SIZE 16 22 24 32 48 64 128 256 512)
  install(
    FILES "${APP_ICON_DIR}/png/fission-${SIZE}.png"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${SIZE}x${SIZE}/apps"
    RENAME fission.png)
endforeach()
install(FILES "${APP_ICON_DIR}/fission.svg"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
install(FILES config/fission.desktop
        DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
install(TARGETS fission DESTINATION .)
