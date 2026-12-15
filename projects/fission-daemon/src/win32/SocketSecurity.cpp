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
#ifndef NOMINMAX
#  define NOMINMAX 1
#endif
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN 1
#endif

#include "SocketSecurity.hpp"

#include <memory>
#include <string>
#include <vector>

#include <boost/filesystem/operations.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_category.hpp>

#include "absl/log/log.h"

#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

namespace fission_daemon {
namespace {

std::string error_message(DWORD code) {
  return boost::system::error_code(
             static_cast<int>(code),
             boost::system::system_category())
      .message();
}

struct LocalFreeDeleter {
  void operator()(void* p) const noexcept {
    LocalFree(p);
  }
};

template <typename T>
using LocalPtr = std::unique_ptr<T, LocalFreeDeleter>;

// The TOKEN_USER of the process, which holds the SID of the user it runs as.
std::vector<unsigned char> process_user() {
  HANDLE token = nullptr;
  if(!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    LOG(ERROR) << "Failed to open process token: "
               << error_message(GetLastError());
    return {};
  }
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  std::vector<unsigned char> user(size);
  if(!GetTokenInformation(token, TokenUser, user.data(), size, &size)) {
    LOG(ERROR) << "Failed to read process user: " << error_message(GetLastError());
    user.clear();
  }
  CloseHandle(token);
  return user;
}

PSID user_sid(std::vector<unsigned char>& user) {
  return reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid;
}

// Full control for trusted users, and the given rights for signed in users.
LocalPtr<void> make_security_descriptor(wchar_t const* inherit, wchar_t const* user_rights) {
  auto user = process_user();
  if(user.empty()) {
    return nullptr;
  }
  LPWSTR sid = nullptr;
  if(!ConvertSidToStringSidW(user_sid(user), &sid)) {
    LOG(ERROR) << "Failed to convert process user SID: "
               << error_message(GetLastError());
    return nullptr;
  }
  LocalPtr<wchar_t> owned_sid(sid);

  // P stops the folder's permissions being inherited.
  std::wstring const ace_start = std::wstring(L"(A;") + inherit + L";";
  std::wstring const sddl = L"D:P" + ace_start + L"FA;;;SY)" + ace_start +
                            L"FA;;;BA)" + ace_start + L"FA;;;" + sid + L")" +
                            ace_start + user_rights + L";;;AU)";

  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(
         sddl.c_str(),
         SDDL_REVISION_1,
         &descriptor,
         nullptr)) {
    LOG(ERROR) << "Failed to make security descriptor: "
               << error_message(GetLastError());
    return nullptr;
  }
  return LocalPtr<void>(descriptor);
}

bool has_trusted_owner(boost::filesystem::path const& path) {
  PSID owner = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  DWORD const result = GetNamedSecurityInfoW(
      path.c_str(),
      SE_FILE_OBJECT,
      OWNER_SECURITY_INFORMATION,
      &owner,
      nullptr,
      nullptr,
      nullptr,
      &descriptor);
  if(result != ERROR_SUCCESS) {
    LOG(ERROR) << "Failed to read the owner of " << path.string() << ": "
               << error_message(result);
    return false;
  }
  LocalPtr<void> owned_descriptor(descriptor);

  if(IsWellKnownSid(owner, WinLocalSystemSid) ||
     IsWellKnownSid(owner, WinBuiltinAdministratorsSid)) {
    return true;
  }
  auto user = process_user();
  if(!user.empty() && EqualSid(owner, user_sid(user))) {
    return true;
  }
  LOG(ERROR) << path.string()
             << " is owned by a user other than SYSTEM, Administrators or "
                "the daemon's user. Delete it so the daemon can create it.";
  return false;
}

} // namespace

bool prepare_socket_directory(boost::filesystem::path const& dir) {
  boost::system::error_code ec;
  if(dir.has_parent_path()) {
    boost::filesystem::create_directories(dir.parent_path(), ec);
  }

  // Inherited by the socket until set_socket_access replaces it, so users
  // can't connect before then.
  auto descriptor = make_security_descriptor(L"OICI", L"FRFX");
  if(!descriptor) {
    return false;
  }
  SECURITY_ATTRIBUTES attributes = {};
  attributes.nLength = sizeof(attributes);
  attributes.lpSecurityDescriptor = descriptor.get();
  attributes.bInheritHandle = FALSE;
  if(CreateDirectoryW(dir.c_str(), &attributes)) {
    return true;
  }
  if(auto const error = GetLastError(); error != ERROR_ALREADY_EXISTS) {
    LOG(ERROR) << "Failed to create " << dir.string() << ": "
               << error_message(error);
    return false;
  }
  return has_trusted_owner(dir);
}

bool set_socket_access(boost::filesystem::path const& path) {
  auto descriptor = make_security_descriptor(L"", L"FRFW");
  if(!descriptor) {
    return false;
  }
  BOOL present = FALSE;
  BOOL defaulted = FALSE;
  PACL dacl = nullptr;
  if(!GetSecurityDescriptorDacl(descriptor.get(), &present, &dacl, &defaulted)) {
    LOG(ERROR) << "Failed to read access list: " << error_message(GetLastError());
    return false;
  }
  DWORD const result = SetNamedSecurityInfoW(
      const_cast<wchar_t*>(path.c_str()),
      SE_FILE_OBJECT,
      DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
      nullptr,
      nullptr,
      dacl,
      nullptr);
  if(result != ERROR_SUCCESS) {
    LOG(ERROR) << "Failed to set access to " << path.string() << ": "
               << error_message(result);
    return false;
  }
  return true;
}

} // namespace fission_daemon
