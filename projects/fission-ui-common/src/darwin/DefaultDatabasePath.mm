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
#include "fission/ui/SessionLog.hpp"

#import <Foundation/Foundation.h>

namespace fission::ui {

std::string DefaultDatabasePath() {
  NSFileManager* fm = [NSFileManager defaultManager];
  NSError* error = nil;
  NSURL* app_support = [fm URLForDirectory:NSApplicationSupportDirectory
                                  inDomain:NSUserDomainMask
                         appropriateForURL:nil
                                    create:YES
                                     error:&error];
  if (app_support) {
    NSURL* dir = [app_support URLByAppendingPathComponent:@"Fission"
                                              isDirectory:YES];
    if ([fm createDirectoryAtURL:dir
            withIntermediateDirectories:YES
                             attributes:nil
                                  error:&error]) {
      NSURL* db_url = [dir URLByAppendingPathComponent:@"fission.db"];
      if (db_url.path) {
        return db_url.path.UTF8String;
      }
    }
  }
  return "fission.db";
}

} // namespace fission::ui
