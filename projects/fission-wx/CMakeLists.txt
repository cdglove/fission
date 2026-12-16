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

project(fission-wx LANGUAGES CXX)

if(APPLE)
  enable_language(OBJCXX)
endif()

find_package(Boost REQUIRED iostreams serialization)
find_package(absl REQUIRED)
find_package(daily REQUIRED)

find_package(wxWidgets REQUIRED)

if(WIN32)
  set(PLATFORM_DEFINES "_WIN32_WINNT=0x0A00")
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_SIMULATE_ID STREQUAL
                                              "MSVC")
  # BOOST_ASIO_HAS_WORKING_EXPRESSION_SFINAE needs to be defined manually for
  # clang-cl
  set(ADDITIONAL_DEFINES "${PLATFORM_DEFINES}"
                         "BOOST_ASIO_HAS_WORKING_EXPRESSION_SFINAE=1")
endif()

set(HEADERS
  src/AppSettings.hpp
  src/Application.hpp
  src/ByteSize.hpp
  src/ComPtr.hpp
  src/LogWindowSink.hpp
  src/MainFrame.hpp
  src/OptionsDialog.hpp
  src/RecordListView.hpp
)

add_executable(fission-wx WIN32 MACOSX_BUNDLE)

target_sources(fission-wx
  PRIVATE
    $<$<BOOL:${WIN32}>:config/fission.manifest>
    src/Application.cpp
    src/AppSettings.cpp
    src/ByteSize.cpp
    $<$<BOOL:${WIN32}>:src/ComPtr.cpp>
    $<$<BOOL:${WIN32}>:src/Fission.rc>
    src/LogWindowSink.cpp
    src/MainFrame.cpp
    src/OptionsDialog.cpp
    src/RecordListView.cpp
    ${HEADERS}
)

target_compile_features(fission-wx PUBLIC cxx_std_23)

target_link_libraries(
  fission-wx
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
         wx::core
         wx::base)

target_compile_definitions(
  fission-wx
  PUBLIC _CRT_SECURE_NO_DEPRECATE
         ${ADDITIONAL_DEFINES}
         $<$<BOOL:${WIN32}>:_WIN32_WINNT=0x0A00>
         $<$<BOOL:${WIN32}>:WIN32_LEAN_AND_MEAN>)

if(MSVC AND FISSION_STANDALONE)
  target_link_options(
    fission-wx PUBLIC
    "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
endif()

# The application icon. assets/icons/generate_app_icon.py makes these files.
set(APP_ICON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/app")
if(APPLE)
  set(APP_ICON_ICNS "${APP_ICON_DIR}/fission.icns")
  target_sources(fission-wx PRIVATE "${APP_ICON_ICNS}")
  set_source_files_properties("${APP_ICON_ICNS}"
                              PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  # Without an identifier, macOS can't reliably tell builds apart, and may
  # keep showing an icon it saw earlier.
  set_target_properties(
    fission-wx
    PROPERTIES MACOSX_BUNDLE_ICON_FILE fission.icns
               MACOSX_BUNDLE_GUI_IDENTIFIER com.cdglove.fission
               MACOSX_BUNDLE_BUNDLE_NAME Fission)
elseif(UNIX)
  # Embedded as the window icon, so it's there however the program is run.
  set(APP_ICON_WINDOW_SIZES 16 24 32 48 64 128 256)
  set(APP_ICON_DATA "")
  set(APP_ICON_LIST "")
  foreach(SIZE ${APP_ICON_WINDOW_SIZES})
    set(PNG "${APP_ICON_DIR}/png/fission-${SIZE}.png")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PNG}")
    file(READ "${PNG}" BYTES HEX)
    string(REGEX REPLACE "(..)" "0x\\1," BYTES "${BYTES}")
    string(APPEND APP_ICON_DATA
           "inline constexpr unsigned char kAppIcon${SIZE}[] = {${BYTES}};\n")
    string(APPEND APP_ICON_LIST "    {kAppIcon${SIZE}, sizeof(kAppIcon${SIZE})},\n")
  endforeach()
  file(
    CONFIGURE
    OUTPUT "${PROJECT_BINARY_DIR}/generated/AppIcon.hpp"
    CONTENT
      "// Generated from assets/icons/app/png. Changes will be overwritten.
#pragma once

#include <cstddef>

@APP_ICON_DATA@
struct AppIconPng {
  unsigned char const* data;
  std::size_t size;
};

inline constexpr AppIconPng kAppIconPngs[] = {
@APP_ICON_LIST@};
"
    @ONLY)
  target_include_directories(fission-wx PRIVATE "${PROJECT_BINARY_DIR}/generated")

  # Installed where desktops look for applications and their icons.
  include(GNUInstallDirs)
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
endif()

install(TARGETS fission-wx DESTINATION .)