// Copyright (c) 2026 Christopher Glover.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
#ifndef FISSIONDAEMON_WIN32_WINDOWSSERVICE_HPP_
#define FISSIONDAEMON_WIN32_WINDOWSSERVICE_HPP_
#pragma once

#include <string>

namespace fission_daemon {

// How run_windows_service ended.
enum class ServiceResult {
  // The process wasn't started by the service control manager, so it should
  // serve from the console instead.
  NotAService,
  // It served until the service control manager stopped it.
  Stopped,
  // It couldn't start serving, which it logs.
  Failed,
};

// Serves on socket_path as a Windows service until the service control
// manager stops it.
ServiceResult run_windows_service(std::string const& socket_path);

} // namespace fission_daemon

#endif // FISSIONDAEMON_WIN32_WINDOWSSERVICE_HPP_
