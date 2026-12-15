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
#ifndef FISSION_WIN32_RECORDLISTVIEW_HPP
#define FISSION_WIN32_RECORDLISTVIEW_HPP
#pragma once

#include <cstdint>
#include <functional>
#include <memory>

#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/Formatting.hpp"
#include "fission/ui/RecordListColumns.hpp"
#include "fission/ui/RecordListState.hpp"
#include "fission/ui/RecordViewCache.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/SynchronisedDatabase.hpp"
#include "fsdb/View.hpp"

// Virtualized Win32 ListView (LVS_OWNERDATA) backed by RecordViewCache, with
// system file icons and Windows Explorer Shell IContextMenu integration.
class RecordListView : public RecordViewCacheProvider {
 public:
  using ScrollTo = fission::ui::RecordListScrollTo;
  using SelectionStats = fission::ui::SelectionStats;

  RecordListView(void* parent_hwnd, int control_id);
  ~RecordListView();

  RecordListView(RecordListView const&) = delete;
  RecordListView& operator=(RecordListView const&) = delete;

  void* NativeHandle() const;
  void SetFont(void* hfont);
  void SetDpi(unsigned int dpi);
  void Shutdown();

  // Handles WM_NOTIFY messages from the ListView or its Header control.
  // Returns true if handled.
  bool HandleNotify(void* nmhdr, std::intptr_t* result);

  void SetDatabaseOperator(DatabaseOperator* db_operator);

  void HandleDataViewUpdated(
      fsdb::SynchronisedDatabase const& db,
      fsdb::SynchronisedView const& view,
      bool ascending,
      ScrollTo scroll = ScrollTo::SameRecord);
  void HandleViewChanged(fsdb::ViewChanges const& changes);

  SelectionStats GetSelectionStats() const;

  void SetColumnLayout(fission::ui::RecordListLayout const& layout);
  fission::ui::RecordListLayout GetColumnLayout() const;
  void SetSizeScale(fission::ui::ByteSizeScale scale);
  bool ShowSortIndicatorFor(fsdb::RecordAttribute attribute, bool ascending);

  void SetColumnClickHandler(std::function<void(fsdb::RecordAttribute)> handler);
  void SetColumnLayoutChangedHandler(std::function<void()> handler);
  void SetSelectionChangedHandler(std::function<void()> handler);

  class Impl;

 private:
  friend class RecordViewCacheProvider;

  std::unique_ptr<Impl> impl_;
};

#endif // FISSION_WIN32_RECORDLISTVIEW_HPP
