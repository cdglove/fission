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

project(fission-macos LANGUAGES CXX)
enable_language(OBJCXX)

find_package(Boost REQUIRED iostreams serialization)
find_package(absl REQUIRED)
find_package(daily REQUIRED)

set(HEADERS
  src/Application.hpp
  src/ArrangeColumnsDialog.hpp
  src/CallbackTarget.hpp
  src/GlobalHotkey.hpp
  src/MainWindow.hpp
  src/OptionsDialog.hpp
  src/RecordListView.hpp
)

set(SOURCES
  src/Application.mm
  src/ArrangeColumnsDialog.mm
  src/CallbackTarget.mm
  src/GlobalHotkey.mm
  src/MainWindow.mm
  src/OptionsDialog.mm
  src/RecordListView.mm
  src/main.cpp
)

add_executable(fission MACOSX_BUNDLE ${SOURCES} ${HEADERS})

target_compile_features(fission PUBLIC cxx_std_23)
target_compile_options(fission PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)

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
         "-framework Carbon"
         "-framework Cocoa"
         "-framework Quartz"
         "-framework UniformTypeIdentifiers")

set(APP_ICON_ICNS
    "${CMAKE_SOURCE_DIR}/projects/fission-ui-common/assets/icons/app/fission.icns")
target_sources(fission PRIVATE "${APP_ICON_ICNS}")
set_source_files_properties("${APP_ICON_ICNS}"
                            PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

set_target_properties(
  fission
  PROPERTIES LINKER_LANGUAGE CXX
             MACOSX_BUNDLE_ICON_FILE fission.icns
             MACOSX_BUNDLE_GUI_IDENTIFIER com.cdglove.fission
             MACOSX_BUNDLE_BUNDLE_NAME Fission
             MACOSX_BUNDLE_COPYRIGHT "Copyright (c) 2026 Christopher Glover")

install(TARGETS fission DESTINATION .)
