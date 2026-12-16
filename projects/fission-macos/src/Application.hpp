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
#ifndef FISSION_MACOS_APPLICATION_HPP
#define FISSION_MACOS_APPLICATION_HPP
#pragma once

#include <memory>

// Sets up logging, builds the macOS menu bar, opens MainWindow, and runs the
// AppKit event loop.
class Application {
 public:
  Application();
  ~Application();

  Application(Application const&) = delete;
  Application& operator=(Application const&) = delete;

  int Run(int argc, char const* const* argv);

  class Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

#endif // FISSION_MACOS_APPLICATION_HPP
