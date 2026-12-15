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
#ifndef FISSION_PROCESSMEMORY_HPP
#define FISSION_PROCESSMEMORY_HPP
#pragma once

#include <cstdint>
#include <optional>

// Returns the memory used by the current process in bytes, using the same
// measure as the platform's own monitoring tool: physical footprint on macOS
// (Activity Monitor), private commit on Windows (Task Manager) and resident
// set size on Linux (top). Returns nullopt if the query fails or the platform
// is unsupported.
std::optional<std::uint64_t> get_process_memory_usage();

#endif // FISSION_PROCESSMEMORY_HPP
