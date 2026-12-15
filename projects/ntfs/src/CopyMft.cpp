// // Copyright (c) 2026 Christopher Glover.
// //
// // Licensed under the Apache License, Version 2.0 (the "License");
// // you may not use this file except in compliance with the License.
// // You may obtain a copy of the License at
// //
// //     http://www.apache.org/licenses/LICENSE-2.0
// //
// // Unless required by applicable law or agreed to in writing, software
// // distributed under the License is distributed on an "AS IS" BASIS,
// // WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// // See the License for the specific language governing permissions and
// // limitations under the License.
#define NOMINMAX            1
#define WIN32_LEAN_AND_MEAN 1

#include "ntfs/Volume.hpp"

#include <windows.h>
#include <fstream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
  ntfs::Volume c(L"\\\\?\\C:");
  std::ofstream fout("Windows10_ssd.mft", std::ios::binary);
  LARGE_INTEGER size;
  GetFileSizeEx(c.handle(), &size);
  std::vector<char> buffer(1024 * 1024 * 64);
  DWORD read_size = 0;
  while(size.QuadPart != 0) {
    read_size = (DWORD)buffer.size();
    if(size.QuadPart < read_size) {
      read_size = (DWORD)size.QuadPart;
    }

    ReadFile(c.handle(), buffer.data(), read_size, &read_size, nullptr);
    size.QuadPart -= read_size;
    fout.write(buffer.data(), read_size);
  }

  return 0;
}