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
#ifndef FSDB_DARWIN_DATALESSMATERIALIZATION_HPP
#define FSDB_DARWIN_DATALESSMATERIALIZATION_HPP
#pragma once

#include <sys/resource.h>

namespace fsdb {

// Stops this thread materializing dataless files and directories, which
// File Provider domains such as iCloud Drive and Box leave in place of
// content that hasn't been downloaded. Reading one waits on its provider,
// which can take arbitrarily long or never answer a process outside the
// user's session, such as the daemon. With this the read fails with EDEADLK
// instead, so the scan records the directory but not its contents.
class DatalessMaterializationOff {
 public:
  DatalessMaterializationOff()
      : previous_(getiopolicy_np(
            IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
            IOPOL_SCOPE_THREAD)) {
    setiopolicy_np(
        IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
        IOPOL_SCOPE_THREAD,
        IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
  }

  ~DatalessMaterializationOff() {
    if(previous_ >= 0) {
      setiopolicy_np(
          IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
          IOPOL_SCOPE_THREAD,
          previous_);
    }
  }

  DatalessMaterializationOff(DatalessMaterializationOff const&) = delete;
  DatalessMaterializationOff& operator=(DatalessMaterializationOff const&) = delete;

 private:
  int previous_;
};

} // namespace fsdb

#endif // FSDB_DARWIN_DATALESSMATERIALIZATION_HPP
