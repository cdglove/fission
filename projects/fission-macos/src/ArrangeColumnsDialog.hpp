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
#ifndef FISSION_MACOS_ARRANGECOLUMNSDIALOG_HPP
#define FISSION_MACOS_ARRANGECOLUMNSDIALOG_HPP
#pragma once

#include <optional>

#include "fission/ui/RecordListColumns.hpp"

// Shows a modal dialog to toggle and reorder columns. Returns the updated
// layout if the user pressed OK, or std::nullopt if cancelled.
std::optional<fission::ui::RecordListLayout> ShowArrangeColumnsDialog(
    void* parent_window,
    fission::ui::RecordListLayout const& current);

#endif // FISSION_MACOS_ARRANGECOLUMNSDIALOG_HPP
