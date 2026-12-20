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
#include "RecordListView.hpp"

#import <Cocoa/Cocoa.h>
#import <Quartz/Quartz.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include <boost/filesystem/path.hpp>

#include "ArrangeColumnsDialog.hpp"
#include "CallbackTarget.hpp"
#include "fission/ui/Formatting.hpp"
#include "fission/ui/MemoryCategory.hpp"
#include "fission/ui/RecordListState.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"

namespace {

using fission::macos::ToNSString;
using fission::ui::ByteSizeScale;
using fission::ui::ColumnAttributeFromKey;
using fission::ui::ColumnKeyName;
using fission::ui::ColumnTitle;
using fission::ui::ComputeChangedPositions;
using fission::ui::ComputeSelectionStats;
using fission::ui::ComputeUpdatedPositions;
using fission::ui::FormatByteSize;
using fission::ui::FormatTime;
using fission::ui::kMaxDragItems;
using fission::ui::kMaxRestoredSelection;
using fission::ui::ShownPositions;
using fission::ui::ShownRows;
using fission::ui::ToDisplayRow;

NSString* PathToNSString(boost::filesystem::path const& p) {
  return ToNSString(std::string_view(p.c_str(), p.size()));
}

NSString* ColumnIdentifier(fsdb::RecordAttribute attribute) {
  char const* key = ColumnKeyName(attribute);
  return key ? @(key) : @"";
}

std::optional<fsdb::RecordAttribute> AttributeFromIdentifier(
    NSUserInterfaceItemIdentifier identifier) {
  return identifier ? ColumnAttributeFromKey(identifier.UTF8String)
                    : std::nullopt;
}

NSString* ColumnTitleNS(fsdb::RecordAttribute attribute) {
  return @(ColumnTitle(attribute));
}

} // namespace

@interface FissionRecordTableDelegate
    : NSObject <NSTableViewDataSource,
                NSTableViewDelegate,
                NSMenuDelegate,
                QLPreviewPanelDataSource> {
 @public
  RecordListView::Impl* impl_;
}
@end

@interface FissionRecordTableView : NSTableView {
 @public
  RecordListView::Impl* impl_;
}
@end

class RecordListView::Impl {
 public:
  explicit Impl(RecordListView* parent) : cache_(parent) {
    delegate_ = [[FissionRecordTableDelegate alloc] init];
    delegate_->impl_ = this;

    NSWorkspace* ws = [NSWorkspace sharedWorkspace];
    folder_icon_ = [ws iconForContentType:UTTypeFolder];
    folder_icon_.size = NSMakeSize(16.0, 16.0);
    generic_file_icon_ = [ws iconForContentType:UTTypeData];
    generic_file_icon_.size = NSMakeSize(16.0, 16.0);
    extension_icons_ = [NSMutableDictionary dictionary];

    scroll_view_ = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    scroll_view_.hasVerticalScroller = YES;
    scroll_view_.hasHorizontalScroller = YES;
    scroll_view_.borderType = NSBezelBorder;
    scroll_view_.autohidesScrollers = YES;
    scroll_view_.translatesAutoresizingMaskIntoConstraints = NO;

    table_view_ = [[FissionRecordTableView alloc] initWithFrame:NSZeroRect];
    table_view_->impl_ = this;
    table_view_.style = NSTableViewStylePlain;
    table_view_.usesAlternatingRowBackgroundColors = YES;
    table_view_.allowsMultipleSelection = YES;
    table_view_.allowsColumnReordering = YES;
    table_view_.allowsColumnResizing = YES;
    table_view_.allowsEmptySelection = YES;
    table_view_.columnAutoresizingStyle = NSTableViewNoColumnAutoresizing;
    table_view_.rowHeight = 20.0;
    table_view_.intercellSpacing = NSMakeSize(6.0, 2.0);
    table_view_.gridStyleMask = NSTableViewSolidVerticalGridLineMask;
    table_view_.dataSource = delegate_;
    table_view_.delegate = delegate_;
    table_view_.target = actions_.Make([this] { OnDoubleClickRow(); });
    table_view_.doubleAction = @selector(invoke:);
    [table_view_ setDraggingSourceOperationMask:NSDragOperationCopy |
                                                NSDragOperationMove |
                                                NSDragOperationLink |
                                                NSDragOperationGeneric
                                       forLocal:NO];

    row_context_menu_ = [[NSMenu alloc] initWithTitle:@"RowActions"];
    row_context_menu_.delegate = delegate_;
    table_view_.menu = row_context_menu_;

    header_context_menu_ = [[NSMenu alloc] initWithTitle:@"Columns"];
    header_context_menu_.delegate = delegate_;
    table_view_.headerView.menu = header_context_menu_;

    scroll_view_.documentView = table_view_;

    scroll_view_.contentView.postsBoundsChangedNotifications = YES;
    auto alive_flag = alive_;
    scroll_observer_ = [[NSNotificationCenter defaultCenter]
        addObserverForName:NSViewBoundsDidChangeNotification
                    object:scroll_view_.contentView
                     queue:nil
                usingBlock:^(NSNotification*) {
                  if (alive_flag->load(std::memory_order_acquire)) {
                    UpdateCacheHintForVisibleRows();
                  }
                }];
  }

  ~Impl() {
    Shutdown();
  }

  void* NativeView() const {
    return (__bridge void*)scroll_view_;
  }

  void SetDatabaseOperator(DatabaseOperator* db_operator) {
    cache_.SetDatabaseOperator(db_operator);
  }

  void Shutdown() {
    alive_->store(false, std::memory_order_release);
    if (scroll_observer_) {
      [[NSNotificationCenter defaultCenter] removeObserver:scroll_observer_];
      scroll_observer_ = nil;
    }
    table_view_.dataSource = nil;
    table_view_.delegate = nil;
    row_context_menu_.delegate = nil;
    header_context_menu_.delegate = nil;
    cache_.Shutdown();
    db_ = nullptr;
    view_ = nullptr;
  }

  void Post(std::function<void()> f) {
    auto alive_flag = alive_;
    auto fn = std::make_shared<std::function<void()>>(std::move(f));
    dispatch_async(dispatch_get_main_queue(), ^{
      if (!alive_flag->load(std::memory_order_acquire)) {
        return;
      }
      fission::ui::MemoryCategoryScope const scope(
          fission::ui::MemoryCategory::RecordView);
      (*fn)();
    });
  }

  void HandleDataViewUpdated(
      fsdb::SynchronisedDatabase const& db,
      fsdb::SynchronisedView const& synchronised_view,
      bool ascending,
      ScrollTo scroll) {
    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::RecordView);

    ShownRows const rows = CurrentRows();
    std::size_t count = 0;
    ShownPositions const shown = ComputeUpdatedPositions(
        rows, cache_, db, synchronised_view, ascending, scroll, count);

    db_ = &db;
    view_ = &synchronised_view;
    ascending_ = ascending;
    cache_.SetDataView(&db, &synchronised_view, ascending);
    Show(count, shown);
  }

  void HandleViewChanged(fsdb::ViewChanges const& changes) {
    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::RecordView);
    if (!db_ || !view_) {
      return;
    }
    if (changes.reset) {
      HandleDataViewUpdated(*db_, *view_, ascending_, ScrollTo::SameRecord);
      return;
    }

    ShownPositions const shown =
        ComputeChangedPositions(CurrentRows(), row_count_, ascending_, changes);
    std::size_t count = 0;
    {
      auto const reader = db_->reader();
      count = view_->get(reader).size();
    }
    cache_.SetDataView(db_, view_, ascending_);
    Show(count, shown);
  }

  SelectionStats GetSelectionStats() const {
    if (!db_ || !view_) {
      return {};
    }
    NSIndexSet* selected = table_view_.selectedRowIndexes;
    if (selected.count == 0) {
      return {};
    }
    std::vector<long> rows;
    rows.reserve(selected.count);
    std::vector<long>* rows_ptr = &rows;
    [selected enumerateIndexesUsingBlock:^(NSUInteger idx, BOOL* /*stop*/) {
      rows_ptr->push_back(static_cast<long>(idx));
    }];
    return ComputeSelectionStats(*db_, *view_, ascending_, rows);
  }

  void SetColumnLayout(fission::ui::RecordListLayout const& layout) {
    updating_columns_ = true;
    layout_ = layout;

    NSArray<NSTableColumn*>* existing = [table_view_.tableColumns copy];
    for (NSTableColumn* col in existing) {
      [table_view_ removeTableColumn:col];
    }

    auto const visible = layout_.visible();
    auto const& columns = layout_.columns();
    for (fsdb::RecordAttribute const attribute : visible) {
      auto const it = std::ranges::find(
          columns, attribute, &fission::ui::RecordListColumn::attribute);
      NSTableColumn* col =
          [[NSTableColumn alloc] initWithIdentifier:ColumnIdentifier(attribute)];
      col.title = ColumnTitleNS(attribute);
      col.width = it != columns.end() ? static_cast<CGFloat>(it->width) : 100.0;
      col.minWidth = fission::ui::RecordListLayout::kMinWidth;
      col.resizingMask = NSTableColumnUserResizingMask;
      if (attribute == fsdb::RecordAttribute::Size) {
        col.headerCell.alignment = NSTextAlignmentRight;
      }
      [table_view_ addTableColumn:col];
    }

    updating_columns_ = false;
    ApplySortIndicator();
    ReloadVisibleRows();
  }

  fission::ui::RecordListLayout GetColumnLayout() const {
    fission::ui::RecordListLayout result = layout_;
    for (NSTableColumn* col in table_view_.tableColumns) {
      if (auto const attr = AttributeFromIdentifier(col.identifier)) {
        result.set_width(*attr, static_cast<int>(std::lround(col.width)));
      }
    }
    return result;
  }

  void SetSizeScale(ByteSizeScale scale) {
    if (scale != size_scale_) {
      size_scale_ = scale;
      ReloadVisibleRows();
    }
  }

  bool ShowSortIndicatorFor(fsdb::RecordAttribute attribute, bool ascending) {
    bool const changed =
        (attribute != sort_attribute_) || (ascending != sort_ascending_);
    sort_attribute_ = attribute;
    sort_ascending_ = ascending;
    ApplySortIndicator();
    return changed;
  }

  void SetColumnClickHandler(
      std::function<void(fsdb::RecordAttribute)> handler) {
    column_click_handler_ = std::move(handler);
  }

  void SetColumnLayoutChangedHandler(std::function<void()> handler) {
    column_layout_changed_handler_ = std::move(handler);
  }

  void SetSelectionChangedHandler(std::function<void()> handler) {
    selection_changed_handler_ = std::move(handler);
  }

  void ReloadVisibleRows() {
    if (row_count_ == 0) {
      return;
    }
    NSRange const visible = [table_view_ rowsInRect:table_view_.visibleRect];
    if (visible.length == 0) {
      return;
    }
    NSIndexSet* rows = [NSIndexSet indexSetWithIndexesInRange:visible];
    NSIndexSet* cols = [NSIndexSet
        indexSetWithIndexesInRange:NSMakeRange(0, table_view_.numberOfColumns)];
    [table_view_ reloadDataForRowIndexes:rows columnIndexes:cols];
  }

  // Delegate callbacks
  NSInteger RowCount() const {
    return static_cast<NSInteger>(row_count_);
  }

  NSView* CellFor(NSTableColumn* column, NSInteger row) {
    if (!column || row < 0 || static_cast<std::size_t>(row) >= row_count_) {
      return nil;
    }
    auto const attribute = AttributeFromIdentifier(column.identifier);
    if (!attribute) {
      return nil;
    }

    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::RecordView);
    auto const& row_data = cache_.GetRow(static_cast<long>(row));

    bool const is_name = (*attribute == fsdb::RecordAttribute::Name);
    NSUserInterfaceItemIdentifier cell_id =
        is_name ? @"FissionNameCell" : @"FissionTextCell";
    NSTableCellView* cell =
        [table_view_ makeViewWithIdentifier:cell_id owner:delegate_];
    if (!cell) {
      cell = [[NSTableCellView alloc] initWithFrame:NSZeroRect];
      cell.identifier = cell_id;

      NSTextField* text_field = [NSTextField labelWithString:@""];
      text_field.lineBreakMode = NSLineBreakByTruncatingTail;
      text_field.font = [NSFont systemFontOfSize:12.0];
      text_field.translatesAutoresizingMaskIntoConstraints = NO;
      [cell addSubview:text_field];
      cell.textField = text_field;

      if (is_name) {
        NSImageView* image_view = [[NSImageView alloc] initWithFrame:NSZeroRect];
        image_view.imageScaling = NSImageScaleProportionallyDown;
        image_view.translatesAutoresizingMaskIntoConstraints = NO;
        [cell addSubview:image_view];
        cell.imageView = image_view;

        [NSLayoutConstraint activateConstraints:@[
          [image_view.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor
                                                   constant:2.0],
          [image_view.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
          [image_view.widthAnchor constraintEqualToConstant:16.0],
          [image_view.heightAnchor constraintEqualToConstant:16.0],
          [text_field.leadingAnchor
              constraintEqualToAnchor:image_view.trailingAnchor
                             constant:4.0],
          [text_field.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor
                                                    constant:-2.0],
          [text_field.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
        ]];
      } else {
        [NSLayoutConstraint activateConstraints:@[
          [text_field.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor
                                                   constant:2.0],
          [text_field.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor
                                                    constant:-2.0],
          [text_field.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
        ]];
      }
    }

    NSString* text = @"";
    NSTextAlignment alignment = NSTextAlignmentLeft;
    switch (*attribute) {
      case fsdb::RecordAttribute::Name:
        text = PathToNSString(row_data.name);
        cell.imageView.image = IconForRow(row_data);
        break;
      case fsdb::RecordAttribute::Path:
        text = PathToNSString(row_data.parent_path);
        break;
      case fsdb::RecordAttribute::Size:
        alignment = NSTextAlignmentRight;
        if (row_data.size) {
          text = ToNSString(FormatByteSize(*row_data.size, size_scale_));
        }
        break;
      case fsdb::RecordAttribute::ModifiedDate:
        if (row_data.modified) {
          text = ToNSString(FormatTime(*row_data.modified));
        }
        break;
      case fsdb::RecordAttribute::CreatedDate:
        if (row_data.created) {
          text = ToNSString(FormatTime(*row_data.created));
        }
        break;
      case fsdb::RecordAttribute::AccessedDate:
        if (row_data.accessed) {
          text = ToNSString(FormatTime(*row_data.accessed));
        }
        break;
      default:
        break;
    }

    cell.textField.alignment = alignment;
    cell.textField.stringValue = text;
    return cell;
  }

  void OnClickColumn(NSTableColumn* column) {
    if (auto const attribute = AttributeFromIdentifier(column.identifier)) {
      if (column_click_handler_) {
        column_click_handler_(*attribute);
      }
    }
  }

  void OnSelectionChanged() {
    if (!updating_selection_ && selection_changed_handler_) {
      selection_changed_handler_();
    }
    if (preview_panel_ != nil) {
      RefreshQuickLook(preview_panel_);
    }
  }

  FissionRecordTableDelegate* Delegate() const {
    return delegate_;
  }

  void ToggleQuickLook() {
    if ([QLPreviewPanel sharedPreviewPanelExists] &&
        [QLPreviewPanel sharedPreviewPanel].isVisible) {
      [[QLPreviewPanel sharedPreviewPanel] orderOut:nil];
      return;
    }
    if (SelectedOrClickedRows(/*use_clicked=*/false).empty()) {
      return;
    }
    [[QLPreviewPanel sharedPreviewPanel] makeKeyAndOrderFront:nil];
  }

  void BeginQuickLook(QLPreviewPanel* panel) {
    preview_panel_ = panel;
    panel.dataSource = delegate_;
    RefreshQuickLook(panel);
  }

  void EndQuickLook() {
    if (preview_panel_ != nil) {
      preview_panel_.dataSource = nil;
      preview_panel_ = nil;
    }
    quick_look_urls_ = nil;
  }

  void RefreshQuickLook(QLPreviewPanel* panel) {
    quick_look_urls_ = CollectURLs(SelectedOrClickedRows(/*use_clicked=*/false));
    [panel reloadData];
  }

  NSInteger QuickLookItemCount() const {
    return static_cast<NSInteger>(quick_look_urls_.count);
  }

  id<QLPreviewItem> QuickLookItemAt(NSInteger index) const {
    if (index < 0 ||
        static_cast<NSUInteger>(index) >= quick_look_urls_.count) {
      return nil;
    }
    return quick_look_urls_[static_cast<NSUInteger>(index)];
  }

  void CopySelectedFiles() {
    CopyURLsToPasteboard(
        CollectURLs(SelectedOrClickedRows(/*use_clicked=*/false)));
  }

  void OnColumnResized() {
    if (updating_columns_) {
      return;
    }
    layout_ = GetColumnLayout();
    if (column_layout_changed_handler_) {
      column_layout_changed_handler_();
    }
  }

  void OnColumnMoved() {
    if (updating_columns_) {
      return;
    }
    fission::ui::RecordListLayout const current = GetColumnLayout();
    std::vector<fission::ui::RecordListColumn> reordered;
    for (NSTableColumn* col in table_view_.tableColumns) {
      if (auto const attr = AttributeFromIdentifier(col.identifier)) {
        auto const it = std::ranges::find(
            current.columns(),
            *attr,
            &fission::ui::RecordListColumn::attribute);
        if (it != current.columns().end()) {
          reordered.push_back(*it);
        }
      }
    }
    for (fission::ui::RecordListColumn const& col : current.columns()) {
      if (!col.visible) {
        reordered.push_back(col);
      }
    }
    layout_ = fission::ui::RecordListLayout(reordered);
    if (column_layout_changed_handler_) {
      column_layout_changed_handler_();
    }
  }

  id<NSPasteboardWriting> PasteboardWriterForRow(NSInteger row) {
    if (row < 0 || static_cast<std::size_t>(row) >= row_count_) {
      return nil;
    }
    NSIndexSet* selected = table_view_.selectedRowIndexes;
    if ([selected containsIndex:static_cast<NSUInteger>(row)] &&
        selected.count > static_cast<NSUInteger>(kMaxDragItems)) {
      return nil;
    }
    auto const row_data = cache_.GetRow(static_cast<long>(row));
    NSString* path = PathToNSString(row_data.full_path());
    if (path.length == 0) {
      return nil;
    }
    return [NSURL fileURLWithPath:path
                      isDirectory:row_data.record.is_directory() ? YES : NO];
  }

  void PopulateMenu(NSMenu* menu) {
    [menu removeAllItems];
    menu_actions_.Clear();
    sharing_picker_ = nil;

    auto set_visible_image = [](NSMenuItem* item, NSImage* img) {
      item.image = img;
#if defined(__MAC_27_0) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_27_0
      if (@available(macOS 27.0, *)) {
        item.preferredImageVisibility = NSMenuItemImageVisibilityVisible;
      }
#endif
    };

    auto set_symbol = [](NSMenuItem* item, NSString* symbol_name) {
      if (NSImage* img = [NSImage imageWithSystemSymbolName:symbol_name
                                   accessibilityDescription:nil]) {
        item.image = img;
      }
    };

    auto add_item = [&](NSMenu* target_menu,
                        NSString* title,
                        std::function<void()> cb,
                        NSString* symbol_name = nil) {
      NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title
                                                    action:@selector(invoke:)
                                             keyEquivalent:@""];
      item.target = menu_actions_.Make(std::move(cb));
      if (symbol_name != nil) {
        set_symbol(item, symbol_name);
      }
      [target_menu addItem:item];
      return item;
    };

    if (menu == row_context_menu_) {
      std::vector<long> const rows =
          SelectedOrClickedRows(/*use_clicked=*/true);
      if (rows.empty()) {
        return;
      }

      NSMutableArray<NSURL*>* urls = CollectURLs(rows);
      if (urls.count == 0) {
        return;
      }

      NSWorkspace* ws = [NSWorkspace sharedWorkspace];
      NSArray<NSURL*>* urls_copy = [urls copy];

      add_item(
          menu,
          @"Open",
          [urls_copy] {
            NSWorkspace* workspace = [NSWorkspace sharedWorkspace];
            for (NSURL* url in urls_copy) {
              [workspace openURL:url];
            }
          },
          @"arrow.up.forward.app");

      // Open With submenu populated from LaunchServices for the first item.
      NSURL* first_url = urls_copy.firstObject;
      NSArray<NSURL*>* app_urls = [ws URLsForApplicationsToOpenURL:first_url];
      if (app_urls.count > 0) {
        NSMenu* open_with_menu = [[NSMenu alloc] initWithTitle:@"Open With"];
        NSURL* default_app = [ws URLForApplicationToOpenURL:first_url];
        NSMutableArray<NSURL*>* ordered = [NSMutableArray array];
        if (default_app != nil) {
          [ordered addObject:default_app];
        }
        for (NSURL* app_url in app_urls) {
          if (default_app != nil && [app_url isEqual:default_app]) {
            continue;
          }
          [ordered addObject:app_url];
        }
        for (NSURL* app_url in ordered) {
          NSString* app_name =
              [[NSFileManager defaultManager] displayNameAtPath:app_url.path];
          if (default_app != nil && [app_url isEqual:default_app]) {
            app_name = [app_name stringByAppendingString:@" (default)"];
          }
          NSMenuItem* app_item = add_item(
              open_with_menu, app_name, [urls_copy, app_url] {
                NSWorkspaceOpenConfiguration* config =
                    [NSWorkspaceOpenConfiguration configuration];
                [[NSWorkspace sharedWorkspace]
                                openURLs:urls_copy
                    withApplicationAtURL:app_url
                           configuration:config
                       completionHandler:nil];
              });
          NSImage* app_icon = [ws iconForFile:app_url.path];
          app_icon.size = NSMakeSize(16.0, 16.0);
          set_visible_image(app_item, app_icon);
        }
        NSMenuItem* open_with_item = [[NSMenuItem alloc]
            initWithTitle:@"Open With"
                   action:nil
            keyEquivalent:@""];
        set_symbol(open_with_item, @"square.grid.2x2");
        open_with_item.submenu = open_with_menu;
        [menu addItem:open_with_item];
      }

      add_item(
          menu,
          @"Quick Look",
          [this, urls_copy] {
            quick_look_urls_ = [urls_copy mutableCopy];
            QLPreviewPanel* panel = [QLPreviewPanel sharedPreviewPanel];
            preview_panel_ = panel;
            panel.dataSource = delegate_;
            [panel reloadData];
            [panel makeKeyAndOrderFront:nil];
          },
          @"eye");

      add_item(
          menu,
          @"Reveal in Finder",
          [urls_copy] {
            [[NSWorkspace sharedWorkspace]
                activateFileViewerSelectingURLs:urls_copy];
          },
          @"folder");

      add_item(
          menu,
          @"Open Path",
          [urls_copy] {
            NSMutableSet<NSString*>* seen = [NSMutableSet set];
            NSWorkspace* workspace = [NSWorkspace sharedWorkspace];
            for (NSURL* url in urls_copy) {
              NSURL* parent = [url URLByDeletingLastPathComponent];
              if (parent.path.length > 0 &&
                  ![seen containsObject:parent.path]) {
                [seen addObject:parent.path];
                [workspace openURL:parent];
              }
            }
          },
          @"arrow.turn.up.right");

      [menu addItem:[NSMenuItem separatorItem]];

      sharing_picker_ = [[NSSharingServicePicker alloc] initWithItems:urls_copy];
      NSMenuItem* share_item = sharing_picker_.standardShareMenuItem;
      if (share_item != nil) {
        [menu addItem:share_item];
      }

      [menu addItem:[NSMenuItem separatorItem]];

      add_item(
          menu,
          @"Copy",
          [urls_copy] { CopyURLsToPasteboard(urls_copy); },
          @"doc.on.doc");

      add_item(
          menu,
          @"Copy Full Path",
          [urls_copy] {
            NSMutableArray<NSString*>* paths =
                [NSMutableArray arrayWithCapacity:urls_copy.count];
            for (NSURL* url in urls_copy) {
              if (url.path.length > 0) {
                [paths addObject:url.path];
              }
            }
            CopyStringToPasteboard([paths componentsJoinedByString:@"\n"]);
          },
          @"link");

      add_item(
          menu,
          @"Copy Name",
          [urls_copy] {
            NSMutableArray<NSString*>* names =
                [NSMutableArray arrayWithCapacity:urls_copy.count];
            for (NSURL* url in urls_copy) {
              if (url.lastPathComponent.length > 0) {
                [names addObject:url.lastPathComponent];
              }
            }
            CopyStringToPasteboard([names componentsJoinedByString:@"\n"]);
          },
          @"character.cursor.ibeam");

      [menu addItem:[NSMenuItem separatorItem]];

      add_item(
          menu,
          @"Move to Trash",
          [urls_copy] {
            NSFileManager* fm = [NSFileManager defaultManager];
            for (NSURL* url in urls_copy) {
              NSError* err = nil;
              [fm trashItemAtURL:url resultingItemURL:nil error:&err];
            }
          },
          @"trash");
    } else if (menu == header_context_menu_) {
      auto const& columns = layout_.columns();
      std::size_t const visible_count = layout_.visible().size();
      for (auto const& col : columns) {
        fsdb::RecordAttribute const attr = col.attribute;
        NSMenuItem* item = add_item(menu, ColumnTitleNS(attr), [this, attr] {
          fission::ui::RecordListLayout updated = GetColumnLayout();
          updated.set_visible(attr, !updated.is_visible(attr));
          ChangeColumnLayout(updated);
        });
        item.state =
            col.visible ? NSControlStateValueOn : NSControlStateValueOff;
        if (visible_count == 1 && col.visible) {
          item.enabled = NO;
        }
      }
      [menu addItem:[NSMenuItem separatorItem]];
      add_item(menu, @"Arrange Columns\u2026", [this] {
        fission::ui::RecordListLayout const current = GetColumnLayout();
        if (auto arranged = ShowArrangeColumnsDialog(
                (__bridge void*)scroll_view_.window, current)) {
          ChangeColumnLayout(*arranged);
        }
      });
      add_item(menu, @"Reset Columns", [this] {
        ChangeColumnLayout(fission::ui::RecordListLayout());
      });
    }
  }

 private:
  ShownRows CurrentRows() const {
    ShownRows rows;
    if (row_count_ == 0) {
      return rows;
    }
    NSRange const visible = [table_view_ rowsInRect:table_view_.visibleRect];
    if (visible.length > 0) {
      rows.top = static_cast<long>(visible.location);
    }
    ShownRows* rows_ptr = &rows;
    [table_view_.selectedRowIndexes
        enumerateIndexesUsingBlock:^(NSUInteger idx, BOOL* stop) {
          if (static_cast<long>(rows_ptr->selected.size()) >=
              kMaxRestoredSelection) {
            *stop = YES;
            return;
          }
          rows_ptr->selected.push_back(static_cast<long>(idx));
        }];
    return rows;
  }

  void Show(std::size_t count, ShownPositions const& shown) {
    updating_selection_ = true;
    std::size_t const old_count = row_count_;
    row_count_ = count;

    if (count == 0) {
      [table_view_ reloadData];
      updating_selection_ = false;
      return;
    }

    if (count != old_count) {
      [table_view_ reloadData];
    }

    NSMutableIndexSet* sel_indexes = [NSMutableIndexSet indexSet];
    for (std::size_t at : shown.selected) {
      if (at < count) {
        [sel_indexes
            addIndex:static_cast<NSUInteger>(ToDisplayRow(at, count, ascending_))];
      }
    }
    [table_view_ selectRowIndexes:sel_indexes byExtendingSelection:NO];

    if (shown.top) {
      long const target_row =
          ToDisplayRow(std::min(*shown.top, count - 1), count, ascending_);
      NSRect const row_rect = [table_view_ rectOfRow:target_row];
      [table_view_ scrollPoint:NSMakePoint(table_view_.visibleRect.origin.x,
                                           row_rect.origin.y)];
    }

    if (count == old_count) {
      NSRange const visible = [table_view_ rowsInRect:table_view_.visibleRect];
      if (visible.length > 0 && table_view_.numberOfColumns > 0) {
        NSIndexSet* rows = [NSIndexSet indexSetWithIndexesInRange:visible];
        NSIndexSet* cols = [NSIndexSet
            indexSetWithIndexesInRange:NSMakeRange(
                                           0, table_view_.numberOfColumns)];
        [table_view_ reloadDataForRowIndexes:rows columnIndexes:cols];
      }
    }

    updating_selection_ = false;
    UpdateCacheHintForVisibleRows();
  }

  void UpdateCacheHintForVisibleRows() {
    if (row_count_ == 0) {
      return;
    }
    NSRange const visible = [table_view_ rowsInRect:table_view_.visibleRect];
    if (visible.length == 0) {
      return;
    }
    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::RecordView);
    long const from = static_cast<long>(visible.location);
    long const to = static_cast<long>(visible.location + visible.length - 1);
    cache_.OnCacheHint(from, to);
  }

  void ApplySortIndicator() {
    for (NSTableColumn* col in table_view_.tableColumns) {
      [table_view_ setIndicatorImage:nil inTableColumn:col];
    }
    NSTableColumn* sorted_col = [table_view_
        tableColumnWithIdentifier:ColumnIdentifier(sort_attribute_)];
    if (sorted_col) {
      NSImage* indicator = [NSImage
          imageNamed:(sort_ascending_ ? @"NSAscendingSortIndicator"
                                      : @"NSDescendingSortIndicator")];
      [table_view_ setIndicatorImage:indicator inTableColumn:sorted_col];
      table_view_.highlightedTableColumn = sorted_col;
    } else {
      table_view_.highlightedTableColumn = nil;
    }
  }

  void ChangeColumnLayout(fission::ui::RecordListLayout const& updated) {
    SetColumnLayout(updated);
    if (column_layout_changed_handler_) {
      column_layout_changed_handler_();
    }
  }

  NSImage* IconForRow(RecordViewCache::RowData const& row_data) {
    if (row_data.record.is_directory()) {
      return folder_icon_;
    }
    if (!row_data.name.has_extension()) {
      return generic_file_icon_;
    }
    std::string ext = row_data.name.extension().string();
    if (!ext.empty() && ext.front() == '.') {
      ext.erase(ext.begin());
    }
    if (ext.empty()) {
      return generic_file_icon_;
    }
    NSString* key = [ToNSString(ext) lowercaseString];
    if (key.length == 0) {
      return generic_file_icon_;
    }
    if (NSImage* cached = extension_icons_[key]) {
      return cached;
    }
    UTType* type = [UTType typeWithFilenameExtension:key];
    NSImage* icon = type ? [[NSWorkspace sharedWorkspace] iconForContentType:type]
                         : generic_file_icon_;
    icon.size = NSMakeSize(16.0, 16.0);
    extension_icons_[key] = icon;
    return icon;
  }

  static void CopyStringToPasteboard(NSString* str) {
    NSPasteboard* pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:str forType:NSPasteboardTypeString];
  }

  static void CopyURLsToPasteboard(NSArray<NSURL*>* urls) {
    if (urls.count == 0) {
      return;
    }
    NSPasteboard* pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb writeObjects:urls];
  }

  std::vector<long> SelectedOrClickedRows(bool use_clicked) const {
    std::vector<long> rows;
    NSIndexSet* selected = table_view_.selectedRowIndexes;
    if (use_clicked) {
      NSInteger const clicked = table_view_.clickedRow;
      if (clicked < 0 || static_cast<std::size_t>(clicked) >= row_count_) {
        return rows;
      }
      if (![selected containsIndex:static_cast<NSUInteger>(clicked)]) {
        rows.push_back(static_cast<long>(clicked));
        return rows;
      }
    }
    std::vector<long>* rows_ptr = &rows;
    std::size_t const count = row_count_;
    [selected enumerateIndexesUsingBlock:^(NSUInteger idx, BOOL* stop) {
      if (static_cast<long>(rows_ptr->size()) >= kMaxDragItems) {
        *stop = YES;
        return;
      }
      if (idx < count) {
        rows_ptr->push_back(static_cast<long>(idx));
      }
    }];
    return rows;
  }

  NSMutableArray<NSURL*>* CollectURLs(std::vector<long> const& rows) {
    NSMutableArray<NSURL*>* urls =
        [NSMutableArray arrayWithCapacity:rows.size()];
    for (long const r : rows) {
      if (r < 0 || static_cast<std::size_t>(r) >= row_count_) {
        continue;
      }
      auto const data = cache_.GetRow(r);
      NSString* path = PathToNSString(data.full_path());
      if (path.length > 0) {
        [urls addObject:[NSURL fileURLWithPath:path
                                   isDirectory:data.record.is_directory()
                                                   ? YES
                                                   : NO]];
      }
    }
    return urls;
  }

  void OnDoubleClickRow() {
    NSInteger const row = table_view_.clickedRow;
    if (row < 0 || static_cast<std::size_t>(row) >= row_count_) {
      return;
    }
    auto const& row_data = cache_.GetRow(static_cast<long>(row));
    NSURL* url = [NSURL fileURLWithPath:PathToNSString(row_data.full_path())];
    [[NSWorkspace sharedWorkspace] openURL:url];
  }

  std::shared_ptr<std::atomic<bool>> alive_ =
      std::make_shared<std::atomic<bool>>(true);
  fission::macos::ActionRegistry actions_;
  fission::macos::ActionRegistry menu_actions_;
  FissionRecordTableDelegate* delegate_ = nil;
  id scroll_observer_ = nil;

  NSScrollView* scroll_view_ = nil;
  FissionRecordTableView* table_view_ = nil;
  NSMenu* row_context_menu_ = nil;
  NSMenu* header_context_menu_ = nil;
  NSSharingServicePicker* sharing_picker_ = nil;
  QLPreviewPanel* preview_panel_ = nil;
  NSMutableArray<NSURL*>* quick_look_urls_ = nil;

  NSImage* folder_icon_ = nil;
  NSImage* generic_file_icon_ = nil;
  NSMutableDictionary<NSString*, NSImage*>* extension_icons_ = nil;

  RecordViewCache cache_;
  fsdb::SynchronisedDatabase const* db_ = nullptr;
  fsdb::SynchronisedView const* view_ = nullptr;
  bool ascending_ = true;
  std::size_t row_count_ = 0;

  fission::ui::RecordListLayout layout_;
  ByteSizeScale size_scale_ = ByteSizeScale::Kibibytes;
  fsdb::RecordAttribute sort_attribute_ = fsdb::RecordAttribute::Path;
  bool sort_ascending_ = true;
  bool updating_columns_ = false;
  bool updating_selection_ = false;

  std::function<void(fsdb::RecordAttribute)> column_click_handler_;
  std::function<void()> column_layout_changed_handler_;
  std::function<void()> selection_changed_handler_;
};

@implementation FissionRecordTableDelegate
- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView {
  (void)tableView;
  return impl_->RowCount();
}
- (NSView*)tableView:(NSTableView*)tableView
    viewForTableColumn:(NSTableColumn*)tableColumn
                   row:(NSInteger)row {
  (void)tableView;
  return impl_->CellFor(tableColumn, row);
}
- (id<NSPasteboardWriting>)tableView:(NSTableView*)tableView
              pasteboardWriterForRow:(NSInteger)row {
  (void)tableView;
  return impl_->PasteboardWriterForRow(row);
}
- (void)tableView:(NSTableView*)tableView
    didClickTableColumn:(NSTableColumn*)tableColumn {
  (void)tableView;
  impl_->OnClickColumn(tableColumn);
}
- (void)tableViewSelectionDidChange:(NSNotification*)notification {
  (void)notification;
  impl_->OnSelectionChanged();
}
- (void)tableViewColumnDidResize:(NSNotification*)notification {
  (void)notification;
  impl_->OnColumnResized();
}
- (void)tableViewColumnDidMove:(NSNotification*)notification {
  (void)notification;
  impl_->OnColumnMoved();
}
- (void)menuNeedsUpdate:(NSMenu*)menu {
  impl_->PopulateMenu(menu);
}
- (NSInteger)numberOfPreviewItemsInPreviewPanel:(QLPreviewPanel*)panel {
  (void)panel;
  return impl_->QuickLookItemCount();
}
- (id<QLPreviewItem>)previewPanel:(QLPreviewPanel*)panel
               previewItemAtIndex:(NSInteger)index {
  (void)panel;
  return impl_->QuickLookItemAt(index);
}
@end

@implementation FissionRecordTableView
- (void)keyDown:(NSEvent*)event {
  NSEventModifierFlags const mods =
      event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  if (mods == 0 && [event.characters isEqualToString:@" "]) {
    impl_->ToggleQuickLook();
    return;
  }
  [super keyDown:event];
}
- (void)copy:(id)sender {
  (void)sender;
  impl_->CopySelectedFiles();
}
- (BOOL)acceptsPreviewPanelControl:(QLPreviewPanel*)panel {
  (void)panel;
  return YES;
}
- (void)beginPreviewPanelControl:(QLPreviewPanel*)panel {
  impl_->BeginQuickLook(panel);
}
- (void)endPreviewPanelControl:(QLPreviewPanel*)panel {
  (void)panel;
  impl_->EndQuickLook();
}
@end

// ----------------------------------------------------------------------------
// RecordViewCacheProvider integration
// ----------------------------------------------------------------------------

// NOLINTNEXTLINE(performance-unnecessary-value-param)
void RecordViewCacheProvider::Post(std::function<void()> f) {
  static_cast<RecordListView*>(this)->impl_->Post(std::move(f));
}

void RecordViewCacheProvider::RowsUpdated() {
  static_cast<RecordListView*>(this)->impl_->ReloadVisibleRows();
}

// ----------------------------------------------------------------------------
// RecordListView public C++ API
// ----------------------------------------------------------------------------

RecordListView::RecordListView() : impl_(std::make_unique<Impl>(this)) {
}

RecordListView::~RecordListView() = default;

void* RecordListView::NativeView() const {
  return impl_->NativeView();
}

void RecordListView::SetDatabaseOperator(DatabaseOperator* db_operator) {
  impl_->SetDatabaseOperator(db_operator);
}

void RecordListView::Shutdown() {
  impl_->Shutdown();
}

void RecordListView::HandleDataViewUpdated(
    fsdb::SynchronisedDatabase const& db,
    fsdb::SynchronisedView const& synchronised_view,
    bool ascending,
    ScrollTo scroll) {
  impl_->HandleDataViewUpdated(db, synchronised_view, ascending, scroll);
}

void RecordListView::HandleViewChanged(fsdb::ViewChanges const& changes) {
  impl_->HandleViewChanged(changes);
}

RecordListView::SelectionStats RecordListView::GetSelectionStats() const {
  return impl_->GetSelectionStats();
}

void RecordListView::SetColumnLayout(
    fission::ui::RecordListLayout const& layout) {
  impl_->SetColumnLayout(layout);
}

fission::ui::RecordListLayout RecordListView::GetColumnLayout() const {
  return impl_->GetColumnLayout();
}

void RecordListView::SetSizeScale(ByteSizeScale scale) {
  impl_->SetSizeScale(scale);
}

bool RecordListView::ShowSortIndicatorFor(
    fsdb::RecordAttribute attribute,
    bool ascending) {
  return impl_->ShowSortIndicatorFor(attribute, ascending);
}

void RecordListView::SetColumnClickHandler(
    std::function<void(fsdb::RecordAttribute)> handler) {
  impl_->SetColumnClickHandler(std::move(handler));
}

void RecordListView::SetColumnLayoutChangedHandler(
    std::function<void()> handler) {
  impl_->SetColumnLayoutChangedHandler(std::move(handler));
}

void RecordListView::SetSelectionChangedHandler(std::function<void()> handler) {
  impl_->SetSelectionChangedHandler(std::move(handler));
}
