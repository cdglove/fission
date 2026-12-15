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
#ifndef FSDB_SRC_WIN32_RECORDCOLLECTORMFT_HPP
#define FSDB_SRC_WIN32_RECORDCOLLECTORMFT_HPP
#pragma once

#include <functional>
#include <span>

#include "CollectsPath.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"
#include "ntfs/MftParser.hpp"

namespace fsdb {

// Populates adder from a flat list of NTFS MFT records below root_id
// (which already represents root_path in adder.target()).
void populate_from_mft_records(
    BulkRecordAdder& adder,
    Directory root_id,
    PathView root_path,
    std::span<ntfs::MftRecord const> records,
    detail::Exclusions const& excluded,
    std::function<void()> const& on_directory_added = {});

// If path is the root mount point of an NTFS volume and the MFT can be read,
// populates adder from the MFT and returns true. Otherwise returns false so
// the caller can fall back to directory enumeration.
bool try_collect_mft(
    PathView path,
    Directory path_id,
    std::span<Path const> excluded_paths,
    BulkRecordAdder& adder,
    std::function<void()> const& on_directory_added);

} // namespace fsdb

#endif // FSDB_SRC_WIN32_RECORDCOLLECTORMFT_HPP
