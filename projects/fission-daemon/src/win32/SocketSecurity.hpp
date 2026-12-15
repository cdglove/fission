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
#ifndef FISSIONDAEMON_WIN32_SOCKETSECURITY_HPP_
#define FISSIONDAEMON_WIN32_SOCKETSECURITY_HPP_
#pragma once

#include <boost/filesystem/path.hpp>

namespace fission_daemon {

// The daemon's user, SYSTEM and Administrators are trusted. Nobody else may
// change the socket or the directory it's in, or they could put their own
// socket in its place.

// Creates dir so only trusted users can change it. If it already exists, it
// has to be owned by one of them. Logs why if not.
bool prepare_socket_directory(boost::filesystem::path const& dir);

// Lets signed in users connect to the socket at path, and only trusted
// users change it. Logs why if not.
bool set_socket_access(boost::filesystem::path const& path);

} // namespace fission_daemon

#endif // FISSIONDAEMON_WIN32_SOCKETSECURITY_HPP_
