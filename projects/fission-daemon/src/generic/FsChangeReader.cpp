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

// For platforms without a change history to read. Every request reports no
// changes, so databases are only updated by scanning.

#include "fission_daemon/FsChangeReader.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace fission_daemon {

class FsChangeReader::Impl {};

FsChangeReader::FsChangeReader(std::size_t /*page_bytes*/)
    : impl_(std::make_unique<Impl>()) {
}
FsChangeReader::~FsChangeReader() = default;
FsChangeReader::FsChangeReader(FsChangeReader&&) noexcept = default;
FsChangeReader& FsChangeReader::operator=(FsChangeReader&&) noexcept = default;

std::uint64_t FsChangeReader::get_current_change_id(
    std::vector<std::string> const& /*paths*/) const {
  return 0;
}

std::vector<std::string> FsChangeReader::history_ids(
    std::vector<std::string> const& /*paths*/) const {
  return {};
}

Status FsChangeReader::get_changes_since(
    RequestChangesSince const& /*request*/,
    ChangesSinceResponse& response) {
  response = ChangesSinceResponse();
  return Status::ok_status();
}

} // namespace fission_daemon
