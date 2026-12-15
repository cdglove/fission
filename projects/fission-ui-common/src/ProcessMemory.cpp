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
#ifdef _WIN32
#  define NOMINMAX            1
#  define WIN32_LEAN_AND_MEAN 1
#endif

#include "fission/ui/ProcessMemory.hpp"

#include <cstdint>
#include <optional>

#include <boost/predef.h>

// clang-format off
#if BOOST_OS_WINDOWS
#  include <windows.h>
#  include <psapi.h>
#elif BOOST_OS_MACOS
#  include <mach/mach.h>
#elif BOOST_OS_LINUX
#  include <unistd.h>
#  include <cstdlib>
#  include <fstream>
#  include <string>
#endif
// clang-format on

std::optional<std::uint64_t> get_process_memory_usage() {
#if BOOST_OS_WINDOWS
  PROCESS_MEMORY_COUNTERS_EX counters = {};
  if(!GetProcessMemoryInfo(
         GetCurrentProcess(),
         reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
         sizeof(counters))) {
    return std::nullopt;
  }
  return counters.PrivateUsage;
#elif BOOST_OS_MACOS
  task_vm_info_data_t info = {};
  mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
  if(task_info(
         mach_task_self(),
         TASK_VM_INFO,
         reinterpret_cast<task_info_t>(&info),
         &count) != KERN_SUCCESS) {
    return std::nullopt;
  }
  return info.phys_footprint;
#elif BOOST_OS_LINUX
  // Prefer private memory (Private_Clean + Private_Dirty + Swap) from
  // smaps_rollup so shared library pages aren't counted, matching Windows'
  // PrivateUsage and macOS's phys_footprint.
  if(std::ifstream rollup("/proc/self/smaps_rollup"); rollup) {
    std::uint64_t private_kb = 0;
    bool found = false;
    std::string line;
    while(std::getline(rollup, line)) {
      if(line.starts_with("Private_Clean:") ||
         line.starts_with("Private_Dirty:") || line.starts_with("Swap:")) {
        std::size_t const colon = line.find(':');
        if(colon != std::string::npos) {
          char const* p = line.c_str() + colon + 1;
          char* end = nullptr;
          std::uint64_t const value = std::strtoull(p, &end, 10);
          if(end != p) {
            private_kb += value;
            found = true;
          }
        }
      }
    }
    if(found) {
      return private_kb * 1024;
    }
  }

  // Fallback for older kernels without smaps_rollup: statm resident - shared.
  std::ifstream statm("/proc/self/statm");
  std::uint64_t size_pages = 0;
  std::uint64_t resident_pages = 0;
  std::uint64_t shared_pages = 0;
  if(!(statm >> size_pages >> resident_pages >> shared_pages)) {
    return std::nullopt;
  }
  long const page_size = sysconf(_SC_PAGESIZE);
  if(page_size <= 0) {
    return std::nullopt;
  }
  std::uint64_t const private_pages = resident_pages > shared_pages
                                          ? resident_pages - shared_pages
                                          : 0;
  return private_pages * static_cast<std::uint64_t>(page_size);
#else
  return std::nullopt;
#endif
}
