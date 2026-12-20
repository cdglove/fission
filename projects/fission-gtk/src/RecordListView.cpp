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

#include <gtk/gtk.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <boost/filesystem/path.hpp>

#include "ArrangeColumnsDialog.hpp"
#include "fission/ui/Formatting.hpp"
#include "fission/ui/MemoryCategory.hpp"
#include "fission/ui/RecordListState.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"

// ----------------------------------------------------------------------------
// Lightweight virtual GListModel (O(1) memory for millions of rows)
// ----------------------------------------------------------------------------

#define FISSION_TYPE_ROW_ITEM (fission_row_item_get_type())
G_DECLARE_FINAL_TYPE(FissionRowItem, fission_row_item, FISSION, ROW_ITEM, GObject)

struct _FissionRowItem {
  GObject parent_instance;
  guint index;
};

G_DEFINE_TYPE(FissionRowItem, fission_row_item, G_TYPE_OBJECT)

static void fission_row_item_class_init(FissionRowItemClass* /*klass*/) {
}

static void fission_row_item_init(FissionRowItem* self) {
  self->index = 0;
}

static FissionRowItem* fission_row_item_new(guint index) {
  auto* item = static_cast<FissionRowItem*>(
      g_object_new(FISSION_TYPE_ROW_ITEM, nullptr));
  item->index = index;
  return item;
}

#define FISSION_TYPE_ROW_MODEL (fission_row_model_get_type())
G_DECLARE_FINAL_TYPE(FissionRowModel, fission_row_model, FISSION, ROW_MODEL, GObject)

struct _FissionRowModel {
  GObject parent_instance;
  guint count;
};

static GType fission_row_model_get_item_type(GListModel* /*list*/) {
  return FISSION_TYPE_ROW_ITEM;
}

static guint fission_row_model_get_n_items(GListModel* list) {
  return FISSION_ROW_MODEL(list)->count;
}

static gpointer fission_row_model_get_item(GListModel* list, guint position) {
  auto* self = FISSION_ROW_MODEL(list);
  if(position >= self->count) {
    return nullptr;
  }
  return fission_row_item_new(position);
}

static void fission_row_model_iface_init(GListModelInterface* iface) {
  iface->get_item_type = fission_row_model_get_item_type;
  iface->get_n_items = fission_row_model_get_n_items;
  iface->get_item = fission_row_model_get_item;
}

G_DEFINE_TYPE_WITH_CODE(
    FissionRowModel,
    fission_row_model,
    G_TYPE_OBJECT,
    G_IMPLEMENT_INTERFACE(G_TYPE_LIST_MODEL, fission_row_model_iface_init))

static void fission_row_model_class_init(FissionRowModelClass* /*klass*/) {
}

static void fission_row_model_init(FissionRowModel* self) {
  self->count = 0;
}

static void fission_row_model_set_count(FissionRowModel* self, guint count) {
  guint const old_count = self->count;
  if(count == old_count) {
    return;
  }
  self->count = count;
  if(count > old_count) {
    g_list_model_items_changed(G_LIST_MODEL(self), old_count, 0, count - old_count);
  }
  else {
    g_list_model_items_changed(G_LIST_MODEL(self), count, old_count - count, 0);
  }
}

namespace {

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

char const* ColumnId(fsdb::RecordAttribute attribute) {
  char const* key = ColumnKeyName(attribute);
  return key ? key : "";
}

std::optional<fsdb::RecordAttribute> AttributeFromId(char const* id) {
  return id ? ColumnAttributeFromKey(id) : std::nullopt;
}

std::string PathToUtf8(boost::filesystem::path const& p) {
  std::string const raw = p.string();
  if(g_utf8_validate(raw.data(), static_cast<gssize>(raw.size()), nullptr)) {
    return raw;
  }
  gchar* valid = g_utf8_make_valid(raw.data(), static_cast<gssize>(raw.size()));
  std::string result = valid ? valid : "";
  g_free(valid);
  return result;
}

void OpenPathWithSystem(GtkWidget* widget, boost::filesystem::path const& path) {
  GFile* file = g_file_new_for_path(path.c_str());
  GtkWindow* win = GTK_WINDOW(gtk_widget_get_root(widget));
  GtkFileLauncher* launcher = gtk_file_launcher_new(file);
  gtk_file_launcher_launch(launcher, win, nullptr, nullptr, nullptr);
  g_object_unref(launcher);
  g_object_unref(file);
}

void RevealInFileManager(GtkWidget* widget, boost::filesystem::path const& path) {
  GFile* file = g_file_new_for_path(path.c_str());
  GtkWindow* win = GTK_WINDOW(gtk_widget_get_root(widget));
  GtkFileLauncher* launcher = gtk_file_launcher_new(file);
  gtk_file_launcher_open_containing_folder(launcher, win, nullptr, nullptr, nullptr);
  g_object_unref(launcher);
  g_object_unref(file);
}

bool CallFileManager1(
    char const* method,
    std::vector<boost::filesystem::path> const& paths) {
  if(paths.empty()) {
    return false;
  }
  GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
  if(!bus) {
    return false;
  }
  GVariantBuilder uris;
  g_variant_builder_init(&uris, G_VARIANT_TYPE("as"));
  for(auto const& path : paths) {
    GFile* file = g_file_new_for_path(path.c_str());
    char* uri = g_file_get_uri(file);
    if(uri) {
      g_variant_builder_add(&uris, "s", uri);
      g_free(uri);
    }
    g_object_unref(file);
  }
  g_dbus_connection_call(
      bus,
      "org.freedesktop.FileManager1",
      "/org/freedesktop/FileManager1",
      "org.freedesktop.FileManager1",
      method,
      g_variant_new("(ass)", &uris, ""),
      nullptr,
      G_DBUS_CALL_FLAGS_NONE,
      -1,
      nullptr,
      nullptr,
      nullptr);
  g_object_unref(bus);
  return true;
}

void CopyFilesToClipboard(
    GtkWidget* widget,
    std::vector<boost::filesystem::path> const& paths) {
  GSList* files = nullptr;
  for(auto const& path : paths) {
    if(!path.empty()) {
      files = g_slist_prepend(files, g_file_new_for_path(path.c_str()));
    }
  }
  if(!files) {
    return;
  }
  files = g_slist_reverse(files);
  GdkFileList* file_list = gdk_file_list_new_from_list(files);
  g_slist_free_full(files, g_object_unref);

  GdkContentProvider* provider = gdk_content_provider_new_typed(
      GDK_TYPE_FILE_LIST,
      file_list);
  g_boxed_free(GDK_TYPE_FILE_LIST, file_list);

  GdkClipboard* clipboard = gtk_widget_get_clipboard(widget);
  gdk_clipboard_set_content(clipboard, provider);
  g_object_unref(provider);
}

gint DummySortCompare(gconstpointer /*a*/, gconstpointer /*b*/, gpointer /*d*/) {
  return GTK_ORDERING_EQUAL;
}

} // namespace

class RecordListView::Impl {
 public:
  explicit Impl(RecordListView* owner)
      : cache_(owner) {
    folder_icon_ = g_themed_icon_new("folder");
    generic_file_icon_ = g_themed_icon_new("text-x-generic");

    model_ = static_cast<FissionRowModel*>(
        g_object_new(FISSION_TYPE_ROW_MODEL, nullptr));
    selection_ = gtk_multi_selection_new(G_LIST_MODEL(g_object_ref(model_)));
    g_signal_connect(
        selection_,
        "selection-changed",
        G_CALLBACK(
            +[](GtkSelectionModel* /*sel*/, guint /*pos*/, guint /*n*/, gpointer data) {
              auto* self = static_cast<Impl*>(data);
              if(!self->updating_selection_ && self->selection_changed_handler_) {
                self->selection_changed_handler_();
              }
            }),
        this);

    column_view_ = gtk_column_view_new(GTK_SELECTION_MODEL(selection_));
    gtk_column_view_set_show_column_separators(GTK_COLUMN_VIEW(column_view_), TRUE);
    gtk_column_view_set_reorderable(GTK_COLUMN_VIEW(column_view_), TRUE);
    gtk_widget_add_css_class(column_view_, "data-table");

    // Listen for user clicking column headers to sort.
    GtkSorter* sorter = gtk_column_view_get_sorter(GTK_COLUMN_VIEW(column_view_));
    g_signal_connect(
        sorter,
        "changed",
        G_CALLBACK(+[](GtkSorter* /*s*/, GtkSorterChange /*c*/, gpointer data) {
          static_cast<Impl*>(data)->OnSorterChanged();
        }),
        this);

    // Listen for column drag reordering.
    GListModel* cols_model = gtk_column_view_get_columns(
        GTK_COLUMN_VIEW(column_view_));
    g_signal_connect(
        cols_model,
        "items-changed",
        G_CALLBACK(+[](GListModel* /*m*/,
                       guint /*pos*/,
                       guint /*rem*/,
                       guint /*add*/,
                       gpointer data) {
          static_cast<Impl*>(data)->OnColumnsReordered();
        }),
        this);

    // Double-click / Enter to open.
    g_signal_connect(
        column_view_,
        "activate",
        G_CALLBACK(+[](GtkColumnView* /*view*/, guint pos, gpointer data) {
          auto* self = static_cast<Impl*>(data);
          if(pos < self->row_count_) {
            auto const& row_data = self->cache_.GetRow(static_cast<long>(pos));
            OpenPathWithSystem(self->column_view_, row_data.full_path());
          }
        }),
        this);

    // Right-click gesture in capture phase for the column header menu
    // (header buttons consume secondary clicks before bubble phase).
    GtkGesture* header_rclick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(
        GTK_GESTURE_SINGLE(header_rclick),
        GDK_BUTTON_SECONDARY);
    gtk_event_controller_set_propagation_phase(
        GTK_EVENT_CONTROLLER(header_rclick),
        GTK_PHASE_CAPTURE);
    g_signal_connect(
        header_rclick,
        "pressed",
        G_CALLBACK(+[](GtkGestureClick* gesture,
                       gint /*n_press*/,
                       gdouble x,
                       gdouble y,
                       gpointer data) {
          static_cast<Impl*>(data)->OnHeaderRightClick(gesture, x, y);
        }),
        this);
    gtk_widget_add_controller(column_view_, GTK_EVENT_CONTROLLER(header_rclick));

    // Right-click gesture in bubble phase for the row context menu
    // (runs after GtkListView updates selection).
    GtkGesture* row_rclick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(row_rclick), GDK_BUTTON_SECONDARY);
    g_signal_connect(
        row_rclick,
        "pressed",
        G_CALLBACK(+[](GtkGestureClick* /*gesture*/,
                       gint /*n_press*/,
                       gdouble x,
                       gdouble y,
                       gpointer data) {
          static_cast<Impl*>(data)->OnRowRightClick(x, y);
        }),
        this);
    gtk_widget_add_controller(column_view_, GTK_EVENT_CONTROLLER(row_rclick));

    // Drag source in bubble phase so row selection and column header
    // reordering/resizing still run first.
    GtkDragSource* drag_source = gtk_drag_source_new();
    gtk_drag_source_set_actions(
        drag_source,
        static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK));
    g_signal_connect(
        drag_source,
        "prepare",
        G_CALLBACK(+[](GtkDragSource* /*source*/,
                       gdouble x,
                       gdouble y,
                       gpointer data) -> GdkContentProvider* {
          return static_cast<Impl*>(data)->OnDragPrepare(x, y);
        }),
        this);
    g_signal_connect(
        drag_source,
        "drag-begin",
        G_CALLBACK(+[](GtkDragSource* source, GdkDrag* /*drag*/, gpointer data) {
          static_cast<Impl*>(data)->OnDragBegin(source);
        }),
        this);
    gtk_widget_add_controller(column_view_, GTK_EVENT_CONTROLLER(drag_source));

    scrolled_window_ = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(
        GTK_SCROLLED_WINDOW(scrolled_window_),
        GTK_POLICY_AUTOMATIC,
        GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scrolled_window_), TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled_window_), column_view_);
    gtk_widget_set_hexpand(scrolled_window_, TRUE);
    gtk_widget_set_vexpand(scrolled_window_, TRUE);
  }

  ~Impl() {
    Shutdown();
    for(auto& [_, icon] : extension_icons_) {
      if(icon) {
        g_object_unref(icon);
      }
    }
    if(folder_icon_) {
      g_object_unref(folder_icon_);
    }
    if(generic_file_icon_) {
      g_object_unref(generic_file_icon_);
    }
    if(model_) {
      g_object_unref(model_);
    }
  }

  void* NativeWidget() const {
    return scrolled_window_;
  }

  void Shutdown() {
    alive_->store(false, std::memory_order_release);
    updating_columns_ = true;
    column_click_handler_ = nullptr;
    column_layout_changed_handler_ = nullptr;
    selection_changed_handler_ = nullptr;
    if(cache_hint_idle_id_ != 0) {
      g_source_remove(cache_hint_idle_id_);
      cache_hint_idle_id_ = 0;
    }
    bound_items_.clear();
    cache_.Shutdown();
    db_ = nullptr;
    view_ = nullptr;
  }

  void Post(std::function<void()> f) {
    struct Payload {
      std::shared_ptr<std::atomic<bool>> alive;
      std::function<void()> fn;
    };
    auto* payload = new Payload{alive_, std::move(f)};
    g_idle_add_full(
        G_PRIORITY_DEFAULT,
        [](gpointer data) -> gboolean {
          auto* p = static_cast<Payload*>(data);
          if(p->alive->load(std::memory_order_acquire)) {
            fission::ui::MemoryCategoryScope const scope(
                fission::ui::MemoryCategory::RecordView);
            p->fn();
          }
          return G_SOURCE_REMOVE;
        },
        payload,
        [](gpointer data) { delete static_cast<Payload*>(data); });
  }

  void RefreshBoundRows() {
    for(BoundCell const& entry : bound_items_) {
      BindCell(entry.item, entry.attribute);
    }
  }

  void SetDatabaseOperator(DatabaseOperator* db_operator) {
    cache_.SetDatabaseOperator(db_operator);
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
        rows,
        cache_,
        db,
        synchronised_view,
        ascending,
        scroll,
        count);

    db_ = &db;
    view_ = &synchronised_view;
    ascending_ = ascending;
    cache_.SetDataView(&db, &synchronised_view, ascending);
    Show(count, shown);
  }

  void HandleViewChanged(fsdb::ViewChanges const& changes) {
    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::RecordView);
    if(!db_ || !view_) {
      return;
    }
    if(changes.reset) {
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
    if(!db_ || !view_) {
      return {};
    }
    GtkBitset* bitset = gtk_selection_model_get_selection(
        GTK_SELECTION_MODEL(selection_));
    if(!bitset) {
      return {};
    }
    std::vector<long> rows;
    rows.reserve(static_cast<std::size_t>(gtk_bitset_get_size(bitset)));
    GtkBitsetIter iter;
    guint idx = 0;
    if(gtk_bitset_iter_init_first(&iter, bitset, &idx)) {
      do {
        rows.push_back(static_cast<long>(idx));
      } while(gtk_bitset_iter_next(&iter, &idx));
    }
    gtk_bitset_unref(bitset);
    return ComputeSelectionStats(*db_, *view_, ascending_, rows);
  }

  void SetColumnLayout(fission::ui::RecordListLayout const& layout) {
    updating_columns_ = true;
    layout_ = layout;
    bound_items_.clear();

    GListModel* cols = gtk_column_view_get_columns(GTK_COLUMN_VIEW(column_view_));
    while(g_list_model_get_n_items(cols) > 0) {
      auto* col = static_cast<GtkColumnViewColumn*>(g_list_model_get_item(cols, 0));
      gtk_column_view_remove_column(GTK_COLUMN_VIEW(column_view_), col);
      g_object_unref(col);
    }

    auto const visible = layout_.visible();
    auto const& columns = layout_.columns();
    for(fsdb::RecordAttribute const attr : visible) {
      auto const it = std::ranges::find(
          columns,
          attr,
          &fission::ui::RecordListColumn::attribute);
      auto* ctx = new ColumnContext{alive_, this, attr};

      GtkListItemFactory* factory = gtk_signal_list_item_factory_new();
      g_object_set_data_full(
          G_OBJECT(factory),
          "fission-col-ctx",
          ctx,
          [](gpointer data) { delete static_cast<ColumnContext*>(data); });
      g_signal_connect(
          factory,
          "setup",
          G_CALLBACK(
              +[](GtkSignalListItemFactory* /*f*/, GtkListItem* item, gpointer data) {
                auto* c = static_cast<ColumnContext*>(data);
                if(c->alive->load(std::memory_order_acquire)) {
                  c->impl->SetupCell(item, c->attribute);
                }
              }),
          ctx);
      g_signal_connect(
          factory,
          "bind",
          G_CALLBACK(
              +[](GtkSignalListItemFactory* /*f*/, GtkListItem* item, gpointer data) {
                auto* c = static_cast<ColumnContext*>(data);
                if(c->alive->load(std::memory_order_acquire)) {
                  c->impl->OnBindCell(item, c->attribute);
                }
              }),
          ctx);
      g_signal_connect(
          factory,
          "unbind",
          G_CALLBACK(
              +[](GtkSignalListItemFactory* /*f*/, GtkListItem* item, gpointer data) {
                auto* c = static_cast<ColumnContext*>(data);
                if(c->alive->load(std::memory_order_acquire)) {
                  c->impl->OnUnbindCell(item);
                }
              }),
          ctx);

      GtkColumnViewColumn* col = gtk_column_view_column_new(ColumnTitle(attr), factory);
      gtk_column_view_column_set_id(col, ColumnId(attr));
      gtk_column_view_column_set_resizable(col, TRUE);
      gtk_column_view_column_set_fixed_width(
          col,
          it != columns.end() ? it->width : 100);

      GtkCustomSorter* col_sorter =
          gtk_custom_sorter_new(&DummySortCompare, nullptr, nullptr);
      gtk_column_view_column_set_sorter(col, GTK_SORTER(col_sorter));
      g_object_unref(col_sorter);

      g_signal_connect(
          col,
          "notify::fixed-width",
          G_CALLBACK(+[](GObject* /*obj*/, GParamSpec* /*ps*/, gpointer data) {
            static_cast<Impl*>(data)->OnColumnWidthChanged();
          }),
          this);

      gtk_column_view_append_column(GTK_COLUMN_VIEW(column_view_), col);
      g_object_unref(col);
    }

    updating_columns_ = false;
    ApplySortIndicator();
  }

  fission::ui::RecordListLayout GetColumnLayout() const {
    fission::ui::RecordListLayout result = layout_;
    GListModel* cols = gtk_column_view_get_columns(GTK_COLUMN_VIEW(column_view_));
    guint const n = g_list_model_get_n_items(cols);
    for(guint i = 0; i < n; ++i) {
      auto* col = static_cast<GtkColumnViewColumn*>(g_list_model_get_item(cols, i));
      if(auto const attr = AttributeFromId(gtk_column_view_column_get_id(col))) {
        int const w = gtk_column_view_column_get_fixed_width(col);
        if(w > 0) {
          result.set_width(*attr, w);
        }
      }
      g_object_unref(col);
    }
    return result;
  }

  void SetSizeScale(ByteSizeScale scale) {
    if(scale != size_scale_) {
      size_scale_ = scale;
      RefreshBoundRows();
    }
  }

  bool ShowSortIndicatorFor(fsdb::RecordAttribute attribute, bool ascending) {
    bool const changed = (attribute != sort_attribute_) ||
                         (ascending != sort_ascending_);
    sort_attribute_ = attribute;
    sort_ascending_ = ascending;
    ApplySortIndicator();
    return changed;
  }

  void SetColumnClickHandler(std::function<void(fsdb::RecordAttribute)> handler) {
    column_click_handler_ = std::move(handler);
  }

  void SetColumnLayoutChangedHandler(std::function<void()> handler) {
    column_layout_changed_handler_ = std::move(handler);
  }

  void SetSelectionChangedHandler(std::function<void()> handler) {
    selection_changed_handler_ = std::move(handler);
  }

 private:
  struct ColumnContext {
    std::shared_ptr<std::atomic<bool>> alive;
    Impl* impl;
    fsdb::RecordAttribute attribute;
  };

  struct BoundCell {
    GtkListItem* item;
    fsdb::RecordAttribute attribute;
  };

  void SetupCell(GtkListItem* item, fsdb::RecordAttribute attribute) {
    auto make_inscription = [](float xalign) {
      GtkWidget* ins = gtk_inscription_new("");
      gtk_inscription_set_xalign(GTK_INSCRIPTION(ins), xalign);
      gtk_inscription_set_text_overflow(
          GTK_INSCRIPTION(ins),
          GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
      gtk_inscription_set_min_chars(GTK_INSCRIPTION(ins), 0);
      gtk_inscription_set_nat_chars(GTK_INSCRIPTION(ins), 0);
      gtk_widget_set_hexpand(ins, TRUE);
      return ins;
    };

    if(attribute == fsdb::RecordAttribute::Name) {
      GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
      GtkWidget* img = gtk_image_new();
      gtk_image_set_pixel_size(GTK_IMAGE(img), 16);
      GtkWidget* ins = make_inscription(0.0f);
      gtk_box_append(GTK_BOX(box), img);
      gtk_box_append(GTK_BOX(box), ins);
      gtk_list_item_set_child(item, box);
    }
    else {
      GtkWidget* ins = make_inscription(
          attribute == fsdb::RecordAttribute::Size ? 1.0f : 0.0f);
      gtk_list_item_set_child(item, ins);
    }
  }

  void OnBindCell(GtkListItem* item, fsdb::RecordAttribute attribute) {
    bound_items_.push_back({item, attribute});
    BindCell(item, attribute);
    ScheduleCacheHint();
  }

  void OnUnbindCell(GtkListItem* item) {
    std::erase_if(bound_items_, [item](BoundCell const& entry) {
      return entry.item == item;
    });
  }

  void BindCell(GtkListItem* item, fsdb::RecordAttribute attribute) {
    auto* row_item = FISSION_ROW_ITEM(gtk_list_item_get_item(item));
    if(!row_item || row_item->index >= row_count_) {
      return;
    }
    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::RecordView);
    auto const& row_data = cache_.GetRow(static_cast<long>(row_item->index));

    GtkWidget* child = gtk_list_item_get_child(item);
    if(attribute == fsdb::RecordAttribute::Name) {
      GtkWidget* img = gtk_widget_get_first_child(child);
      GtkWidget* ins = gtk_widget_get_next_sibling(img);
      GIcon* icon = IconForRow(row_data);
      if(gtk_image_get_gicon(GTK_IMAGE(img)) != icon) {
        gtk_image_set_from_gicon(GTK_IMAGE(img), icon);
      }
      std::string const name = PathToUtf8(row_data.name);
      char const* cur = gtk_inscription_get_text(GTK_INSCRIPTION(ins));
      if(!cur || std::strcmp(cur, name.c_str()) != 0) {
        gtk_inscription_set_text(GTK_INSCRIPTION(ins), name.c_str());
      }
      return;
    }

    std::string text;
    switch(attribute) {
      case fsdb::RecordAttribute::Path:
        text = PathToUtf8(row_data.parent_path);
        break;
      case fsdb::RecordAttribute::Size:
        if(row_data.size) {
          text = FormatByteSize(*row_data.size, size_scale_);
        }
        break;
      case fsdb::RecordAttribute::ModifiedDate:
        if(row_data.modified) {
          text = FormatTime(*row_data.modified);
        }
        break;
      case fsdb::RecordAttribute::CreatedDate:
        if(row_data.created) {
          text = FormatTime(*row_data.created);
        }
        break;
      case fsdb::RecordAttribute::AccessedDate:
        if(row_data.accessed) {
          text = FormatTime(*row_data.accessed);
        }
        break;
      default:
        break;
    }
    char const* cur = gtk_inscription_get_text(GTK_INSCRIPTION(child));
    if(!cur || std::strcmp(cur, text.c_str()) != 0) {
      gtk_inscription_set_text(GTK_INSCRIPTION(child), text.c_str());
    }
  }

  void ScheduleCacheHint() {
    if(cache_hint_idle_id_ != 0) {
      return;
    }
    cache_hint_idle_id_ = g_idle_add(
        [](gpointer data) -> gboolean {
          auto* self = static_cast<Impl*>(data);
          self->cache_hint_idle_id_ = 0;
          self->FlushCacheHint();
          return G_SOURCE_REMOVE;
        },
        this);
  }

  void FlushCacheHint() {
    if(bound_items_.empty() || row_count_ == 0) {
      return;
    }
    long min_row = std::numeric_limits<long>::max();
    long max_row = -1;
    for(BoundCell const& entry : bound_items_) {
      auto* row_item = FISSION_ROW_ITEM(gtk_list_item_get_item(entry.item));
      if(row_item && row_item->index < row_count_) {
        long const r = static_cast<long>(row_item->index);
        min_row = std::min(min_row, r);
        max_row = std::max(max_row, r);
      }
    }
    if(max_row >= min_row) {
      fission::ui::MemoryCategoryScope const scope(
          fission::ui::MemoryCategory::RecordView);
      cache_.OnCacheHint(min_row, max_row);
    }
  }

  GIcon* IconForRow(RecordViewCache::RowData const& row_data) {
    if(row_data.record.is_directory()) {
      return folder_icon_;
    }
    if(!row_data.name.has_extension()) {
      return generic_file_icon_;
    }
    std::string ext = row_data.name.extension().string();
    for(char& ch : ext) {
      ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    if(auto const it = extension_icons_.find(ext); it != extension_icons_.end()) {
      return it->second;
    }
    std::string const fake_name = "file" + ext;
    gchar* ctype = g_content_type_guess(fake_name.c_str(), nullptr, 0, nullptr);
    GIcon* icon = ctype ? g_content_type_get_icon(ctype) : nullptr;
    g_free(ctype);
    if(!icon) {
      icon = g_object_ref(generic_file_icon_);
    }
    extension_icons_.emplace(std::move(ext), icon);
    return icon;
  }

  void ApplySortIndicator() {
    updating_sort_ = true;
    GtkColumnViewColumn* target_col = nullptr;
    GListModel* cols = gtk_column_view_get_columns(GTK_COLUMN_VIEW(column_view_));
    guint const n = g_list_model_get_n_items(cols);
    for(guint i = 0; i < n; ++i) {
      auto* col = static_cast<GtkColumnViewColumn*>(g_list_model_get_item(cols, i));
      if(auto const attr = AttributeFromId(gtk_column_view_column_get_id(col));
         attr && *attr == sort_attribute_) {
        target_col = col;
        break;
      }
      g_object_unref(col);
    }
    gtk_column_view_sort_by_column(
        GTK_COLUMN_VIEW(column_view_),
        target_col,
        sort_ascending_ ? GTK_SORT_ASCENDING : GTK_SORT_DESCENDING);
    if(target_col) {
      g_object_unref(target_col);
    }
    updating_sort_ = false;
  }

  void OnSorterChanged() {
    if(updating_sort_ || updating_columns_) {
      return;
    }
    auto* sorter = GTK_COLUMN_VIEW_SORTER(
        gtk_column_view_get_sorter(GTK_COLUMN_VIEW(column_view_)));
    GtkColumnViewColumn* col = gtk_column_view_sorter_get_primary_sort_column(
        sorter);
    if(!col) {
      return;
    }
    if(auto const attr = AttributeFromId(gtk_column_view_column_get_id(col));
       attr && column_click_handler_) {
      column_click_handler_(*attr);
    }
  }

  void OnColumnWidthChanged() {
    if(updating_columns_) {
      return;
    }
    layout_ = GetColumnLayout();
    if(column_layout_changed_handler_) {
      column_layout_changed_handler_();
    }
  }

  void OnColumnsReordered() {
    if(updating_columns_) {
      return;
    }
    GListModel* cols = gtk_column_view_get_columns(GTK_COLUMN_VIEW(column_view_));
    guint const n = g_list_model_get_n_items(cols);
    // Only handle true reorders; ignore column removals (e.g. during widget
    // teardown) so they don't hide columns and overwrite saved settings.
    if(n != layout_.visible().size()) {
      return;
    }
    fission::ui::RecordListLayout const current = GetColumnLayout();
    std::vector<fission::ui::RecordListColumn> reordered;
    for(guint i = 0; i < n; ++i) {
      auto* col = static_cast<GtkColumnViewColumn*>(g_list_model_get_item(cols, i));
      if(auto const attr = AttributeFromId(gtk_column_view_column_get_id(col))) {
        auto const it = std::ranges::find(
            current.columns(),
            *attr,
            &fission::ui::RecordListColumn::attribute);
        if(it != current.columns().end()) {
          reordered.push_back(*it);
        }
      }
      g_object_unref(col);
    }
    for(auto const& col : current.columns()) {
      if(!col.visible) {
        reordered.push_back(col);
      }
    }
    layout_ = fission::ui::RecordListLayout(reordered);
    if(column_layout_changed_handler_) {
      column_layout_changed_handler_();
    }
  }

  ShownRows CurrentRows() const {
    ShownRows rows;
    if(row_count_ == 0) {
      return rows;
    }
    long min_bound = std::numeric_limits<long>::max();
    for(BoundCell const& entry : bound_items_) {
      auto* row_item = FISSION_ROW_ITEM(gtk_list_item_get_item(entry.item));
      if(row_item && row_item->index < row_count_) {
        min_bound = std::min(min_bound, static_cast<long>(row_item->index));
      }
    }
    if(min_bound < static_cast<long>(row_count_)) {
      rows.top = min_bound;
    }

    GtkBitset* bitset = gtk_selection_model_get_selection(
        GTK_SELECTION_MODEL(selection_));
    if(bitset) {
      GtkBitsetIter iter;
      guint idx = 0;
      if(gtk_bitset_iter_init_first(&iter, bitset, &idx)) {
        do {
          if(static_cast<long>(rows.selected.size()) >= kMaxRestoredSelection) {
            break;
          }
          rows.selected.push_back(static_cast<long>(idx));
        } while(gtk_bitset_iter_next(&iter, &idx));
      }
      gtk_bitset_unref(bitset);
    }
    return rows;
  }

  void Show(std::size_t count, ShownPositions const& shown) {
    updating_selection_ = true;
    row_count_ = count;
    fission_row_model_set_count(model_, static_cast<guint>(count));

    if(count > 0) {
      GtkBitset* sel = gtk_bitset_new_empty();
      for(std::size_t at : shown.selected) {
        if(at < count) {
          gtk_bitset_add(
              sel,
              static_cast<guint>(ToDisplayRow(at, count, ascending_)));
        }
      }
      GtkBitset* current_sel = gtk_selection_model_get_selection(
          GTK_SELECTION_MODEL(selection_));
      GtkBitset* mask = current_sel ? gtk_bitset_copy(current_sel)
                                    : gtk_bitset_new_empty();
      if(current_sel) {
        gtk_bitset_unref(current_sel);
      }
      gtk_bitset_union(mask, sel);
      if(!gtk_bitset_is_empty(mask)) {
        gtk_selection_model_set_selection(GTK_SELECTION_MODEL(selection_), sel, mask);
      }
      gtk_bitset_unref(sel);
      gtk_bitset_unref(mask);

      if(shown.top) {
        guint const target = static_cast<guint>(
            ToDisplayRow(std::min(*shown.top, count - 1), count, ascending_));
        GtkAdjustment* vadj = gtk_scrolled_window_get_vadjustment(
            GTK_SCROLLED_WINDOW(scrolled_window_));
        bool const already_at_top = target == 0 && vadj &&
                                    gtk_adjustment_get_value(vadj) <= 0.0;
        if(!already_at_top) {
          gtk_column_view_scroll_to(
              GTK_COLUMN_VIEW(column_view_),
              target,
              nullptr,
              GTK_LIST_SCROLL_NONE,
              nullptr);
        }
      }
    }

    RefreshBoundRows();
    updating_selection_ = false;
    ScheduleCacheHint();
  }

  void ChangeColumnLayout(fission::ui::RecordListLayout const& updated) {
    SetColumnLayout(updated);
    if(column_layout_changed_handler_) {
      column_layout_changed_handler_();
    }
  }

  bool IsHeaderAt(gdouble x, gdouble y) const {
    GtkWidget* picked = gtk_widget_pick(column_view_, x, y, GTK_PICK_DEFAULT);
    for(GtkWidget* w = picked; w && w != column_view_;
        w = gtk_widget_get_parent(w)) {
      char const* css_name = gtk_widget_get_css_name(w);
      if(gtk_widget_has_css_class(w, "header") ||
         (css_name && std::strcmp(css_name, "header") == 0)) {
        return true;
      }
    }
    return false;
  }

  bool IsRowAt(gdouble x, gdouble y) const {
    GtkWidget* picked = gtk_widget_pick(column_view_, x, y, GTK_PICK_DEFAULT);
    for(GtkWidget* w = picked; w && w != column_view_;
        w = gtk_widget_get_parent(w)) {
      char const* css_name = gtk_widget_get_css_name(w);
      if(css_name && std::strcmp(css_name, "row") == 0) {
        return true;
      }
    }
    return false;
  }

  GdkContentProvider* OnDragPrepare(gdouble x, gdouble y) {
    if(!db_ || !view_ || IsHeaderAt(x, y) || !IsRowAt(x, y)) {
      return nullptr;
    }
    GtkBitset* bitset = gtk_selection_model_get_selection(
        GTK_SELECTION_MODEL(selection_));
    if(!bitset) {
      return nullptr;
    }
    guint64 const count = gtk_bitset_get_size(bitset);
    if(count == 0 || count > static_cast<guint64>(kMaxDragItems)) {
      gtk_bitset_unref(bitset);
      return nullptr;
    }

    GSList* files = nullptr;
    bool first = true;
    drag_icon_is_dir_ = false;
    GtkBitsetIter iter;
    guint idx = 0;
    if(gtk_bitset_iter_init_first(&iter, bitset, &idx)) {
      do {
        if(idx < row_count_) {
          auto const row_data = cache_.GetRow(static_cast<long>(idx));
          boost::filesystem::path const full_path = row_data.full_path();
          if(!full_path.empty()) {
            if(first) {
              drag_icon_is_dir_ = row_data.record.is_directory();
              first = false;
            }
            files = g_slist_prepend(files, g_file_new_for_path(full_path.c_str()));
          }
        }
      } while(gtk_bitset_iter_next(&iter, &idx));
    }
    gtk_bitset_unref(bitset);
    if(!files) {
      return nullptr;
    }

    files = g_slist_reverse(files);
    GdkFileList* file_list = gdk_file_list_new_from_list(files);
    g_slist_free_full(files, g_object_unref);

    GdkContentProvider* provider = gdk_content_provider_new_typed(
        GDK_TYPE_FILE_LIST,
        file_list);
    g_boxed_free(GDK_TYPE_FILE_LIST, file_list);
    return provider;
  }

  void OnDragBegin(GtkDragSource* source) const {
    GIcon* icon = drag_icon_is_dir_ ? folder_icon_ : generic_file_icon_;
    if(!icon) {
      return;
    }
    GtkIconTheme* theme = gtk_icon_theme_get_for_display(
        gtk_widget_get_display(column_view_));
    GtkIconPaintable* paintable = gtk_icon_theme_lookup_by_gicon(
        theme,
        icon,
        32,
        gtk_widget_get_scale_factor(column_view_),
        gtk_widget_get_direction(column_view_),
        GTK_ICON_LOOKUP_NONE);
    if(paintable) {
      gtk_drag_source_set_icon(source, GDK_PAINTABLE(paintable), 16, 16);
      g_object_unref(paintable);
    }
  }

  void OnHeaderRightClick(GtkGestureClick* gesture, gdouble x, gdouble y) {
    if(!IsHeaderAt(x, y)) {
      return;
    }
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    ShowHeaderPopover(x, y);
  }

  void OnRowRightClick(gdouble x, gdouble y) {
    if(!IsHeaderAt(x, y)) {
      ShowRowPopover(x, y);
    }
  }

  void ShowHeaderPopover(gdouble x, gdouble y) {
    GtkWidget* popover = gtk_popover_new();
    gtk_widget_set_parent(popover, column_view_);
    GdkRectangle rect = {static_cast<int>(x), static_cast<int>(y), 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &rect);
    gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_margin_top(box, 4);
    gtk_widget_set_margin_bottom(box, 4);
    gtk_widget_set_margin_start(box, 4);
    gtk_widget_set_margin_end(box, 4);

    auto const& columns = layout_.columns();
    std::size_t const visible_count = layout_.visible().size();
    for(auto const& col : columns) {
      GtkWidget* check = gtk_check_button_new_with_label(ColumnTitle(col.attribute));
      gtk_check_button_set_active(GTK_CHECK_BUTTON(check), col.visible ? TRUE : FALSE);
      if(visible_count == 1 && col.visible) {
        gtk_widget_set_sensitive(check, FALSE);
      }
      struct ToggleData {
        Impl* impl;
        fsdb::RecordAttribute attr;
        GtkWidget* popover;
      };
      auto* td = new ToggleData{this, col.attribute, popover};
      g_signal_connect_data(
          check,
          "toggled",
          G_CALLBACK(+[](GtkCheckButton* /*btn*/, gpointer data) {
            auto* d = static_cast<ToggleData*>(data);
            fission::ui::RecordListLayout updated = d->impl->GetColumnLayout();
            updated.set_visible(d->attr, !updated.is_visible(d->attr));
            gtk_popover_popdown(GTK_POPOVER(d->popover));
            d->impl->ChangeColumnLayout(updated);
          }),
          td,
          [](gpointer data, GClosure*) { delete static_cast<ToggleData*>(data); },
          static_cast<GConnectFlags>(0));
      gtk_box_append(GTK_BOX(box), check);
    }

    gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));

    struct ActionData {
      Impl* impl;
      GtkWidget* popover;
      bool reset;
    };

    auto add_btn = [&](char const* label, bool reset) {
      GtkWidget* btn = gtk_button_new_with_label(label);
      gtk_button_set_has_frame(GTK_BUTTON(btn), FALSE);
      auto* ad = new ActionData{this, popover, reset};
      g_signal_connect_data(
          btn,
          "clicked",
          G_CALLBACK(+[](GtkButton* /*b*/, gpointer data) {
            auto* d = static_cast<ActionData*>(data);
            gtk_popover_popdown(GTK_POPOVER(d->popover));
            if(d->reset) {
              d->impl->ChangeColumnLayout(fission::ui::RecordListLayout());
            }
            else {
              GtkWindow* win = GTK_WINDOW(
                  gtk_widget_get_root(d->impl->column_view_));
              auto const current = d->impl->GetColumnLayout();
              if(auto arranged = ShowArrangeColumnsDialog(win, current)) {
                d->impl->ChangeColumnLayout(*arranged);
              }
            }
          }),
          ad,
          [](gpointer data, GClosure*) { delete static_cast<ActionData*>(data); },
          static_cast<GConnectFlags>(0));
      gtk_box_append(GTK_BOX(box), btn);
    };

    add_btn("Arrange columns\u2026", false);
    add_btn("Reset columns", true);

    gtk_popover_set_child(GTK_POPOVER(popover), box);
    g_signal_connect(
        popover,
        "closed",
        G_CALLBACK(+[](GtkPopover* p, gpointer) {
          gtk_widget_unparent(GTK_WIDGET(p));
        }),
        nullptr);
    gtk_popover_popup(GTK_POPOVER(popover));
  }

  void ShowRowPopover(gdouble x, gdouble y) {
    GtkBitset* bitset = gtk_selection_model_get_selection(
        GTK_SELECTION_MODEL(selection_));
    if(!bitset || gtk_bitset_is_empty(bitset)) {
      if(bitset) {
        gtk_bitset_unref(bitset);
      }
      return;
    }

    struct TargetItem {
      boost::filesystem::path full_path;
      boost::filesystem::path parent_path;
      boost::filesystem::path name;
    };
    std::vector<TargetItem> targets;
    targets.reserve(
        std::min(static_cast<std::size_t>(gtk_bitset_get_size(bitset)),
                 static_cast<std::size_t>(kMaxDragItems)));
    GtkBitsetIter iter;
    guint idx = 0;
    if(gtk_bitset_iter_init_first(&iter, bitset, &idx)) {
      do {
        if(static_cast<long>(targets.size()) >= kMaxDragItems) {
          break;
        }
        if(idx < row_count_) {
          auto const row_data = cache_.GetRow(static_cast<long>(idx));
          targets.push_back(TargetItem{
              .full_path = row_data.full_path(),
              .parent_path = row_data.parent_path,
              .name = row_data.name,
          });
        }
      } while(gtk_bitset_iter_next(&iter, &idx));
    }
    gtk_bitset_unref(bitset);
    if(targets.empty()) {
      return;
    }

    std::vector<boost::filesystem::path> full_paths;
    full_paths.reserve(targets.size());
    for(auto const& t : targets) {
      if(!t.full_path.empty()) {
        full_paths.push_back(t.full_path);
      }
    }
    if(full_paths.empty()) {
      return;
    }

    GMenu* root_menu = g_menu_new();
    GSimpleActionGroup* group = g_simple_action_group_new();
    int action_id = 0;

    auto add_action = [&](GMenu* menu,
                          char const* label,
                          std::function<void()> cb,
                          GIcon* icon = nullptr) {
      std::string const name = "act" + std::to_string(action_id++);
      GSimpleAction* action = g_simple_action_new(name.c_str(), nullptr);
      auto* fn = new std::function<void()>(std::move(cb));
      g_signal_connect_data(
          action,
          "activate",
          G_CALLBACK(+[](GSimpleAction* /*a*/, GVariant* /*param*/, gpointer data) {
            (*static_cast<std::function<void()>*>(data))();
          }),
          fn,
          [](gpointer data, GClosure*) {
            delete static_cast<std::function<void()>*>(data);
          },
          static_cast<GConnectFlags>(0));
      g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(action));
      g_object_unref(action);
      std::string const detailed = "row." + name;
      GMenuItem* item = g_menu_item_new(label, detailed.c_str());
      if(icon) {
        g_menu_item_set_icon(item, icon);
      }
      g_menu_append_item(menu, item);
      g_object_unref(item);
    };

    // Section 1: Open, Open With, File Manager, Properties
    GMenu* open_section = g_menu_new();
    add_action(open_section, "Open", [this, full_paths] {
      for(auto const& p : full_paths) {
        OpenPathWithSystem(column_view_, p);
      }
    });

    // Open With submenu from GIO content-type handlers for the first item.
    GFile* first_file = g_file_new_for_path(full_paths[0].c_str());
    GFileInfo* info = g_file_query_info(
        first_file,
        G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
        G_FILE_QUERY_INFO_NONE,
        nullptr,
        nullptr);
    if(info) {
      char const* content_type = g_file_info_get_content_type(info);
      if(content_type) {
        GAppInfo* default_app = g_app_info_get_default_for_type(content_type, FALSE);
        GList* apps = g_app_info_get_all_for_type(content_type);
        if(default_app || apps) {
          GMenu* open_with_menu = g_menu_new();
          auto add_app = [&](GAppInfo* app, bool is_default) {
            char const* app_name = g_app_info_get_display_name(app);
            std::string label = app_name ? app_name : "Application";
            if(is_default) {
              label += " (default)";
            }
            std::shared_ptr<GAppInfo> app_ref(
                static_cast<GAppInfo*>(g_object_ref(app)),
                g_object_unref);
            add_action(
                open_with_menu,
                label.c_str(),
                [app_ref, full_paths] {
                  GList* gfiles = nullptr;
                  for(auto const& p : full_paths) {
                    gfiles = g_list_prepend(gfiles, g_file_new_for_path(p.c_str()));
                  }
                  gfiles = g_list_reverse(gfiles);
                  g_app_info_launch(app_ref.get(), gfiles, nullptr, nullptr);
                  g_list_free_full(gfiles, g_object_unref);
                },
                g_app_info_get_icon(app));
          };

          if(default_app) {
            add_app(default_app, true);
          }
          for(GList* l = apps; l != nullptr; l = l->next) {
            auto* app = static_cast<GAppInfo*>(l->data);
            if(default_app && g_app_info_equal(app, default_app)) {
              continue;
            }
            add_app(app, false);
          }
          g_menu_append_submenu(open_section, "Open With", G_MENU_MODEL(open_with_menu));
          g_object_unref(open_with_menu);
        }
        if(default_app) {
          g_object_unref(default_app);
        }
        g_list_free_full(apps, g_object_unref);
      }
      g_object_unref(info);
    }
    g_object_unref(first_file);

    add_action(open_section, "Show in File Manager", [this, full_paths] {
      if(full_paths.size() == 1) {
        RevealInFileManager(column_view_, full_paths[0]);
      }
      else if(!CallFileManager1("ShowItems", full_paths)) {
        RevealInFileManager(column_view_, full_paths[0]);
      }
    });

    add_action(open_section, "Open Path", [this, targets] {
      std::unordered_set<std::string> seen;
      for(auto const& t : targets) {
        std::string const parent = t.parent_path.string();
        if(!parent.empty() && seen.insert(parent).second) {
          OpenPathWithSystem(column_view_, t.parent_path);
        }
      }
    });

    add_action(open_section, "Properties", [full_paths] {
      CallFileManager1("ShowItemProperties", full_paths);
    });
    g_menu_append_section(root_menu, nullptr, G_MENU_MODEL(open_section));
    g_object_unref(open_section);

    // Section 2: Clipboard
    GMenu* copy_section = g_menu_new();
    add_action(copy_section, "Copy", [this, full_paths] {
      CopyFilesToClipboard(column_view_, full_paths);
    });
    add_action(copy_section, "Copy Full Path", [this, full_paths] {
      std::string joined;
      for(auto const& p : full_paths) {
        if(!joined.empty()) {
          joined.push_back('\n');
        }
        joined += PathToUtf8(p);
      }
      GdkClipboard* cb = gtk_widget_get_clipboard(column_view_);
      gdk_clipboard_set_text(cb, joined.c_str());
    });
    add_action(copy_section, "Copy Name", [this, targets] {
      std::string joined;
      for(auto const& t : targets) {
        if(!joined.empty()) {
          joined.push_back('\n');
        }
        joined += PathToUtf8(t.name);
      }
      GdkClipboard* cb = gtk_widget_get_clipboard(column_view_);
      gdk_clipboard_set_text(cb, joined.c_str());
    });
    g_menu_append_section(root_menu, nullptr, G_MENU_MODEL(copy_section));
    g_object_unref(copy_section);

    // Section 3: Trash
    GMenu* trash_section = g_menu_new();
    add_action(trash_section, "Move to Trash", [full_paths] {
      for(auto const& p : full_paths) {
        GFile* file = g_file_new_for_path(p.c_str());
        g_file_trash(file, nullptr, nullptr);
        g_object_unref(file);
      }
    });
    g_menu_append_section(root_menu, nullptr, G_MENU_MODEL(trash_section));
    g_object_unref(trash_section);

    // Attach the action group to scrolled_window_ (not the ephemeral popover)
    // so actions remain alive after GtkPopoverMenu closes on item click.
    gtk_widget_insert_action_group(scrolled_window_, "row", G_ACTION_GROUP(group));
    g_object_unref(group);

    GtkWidget* popover = gtk_popover_menu_new_from_model_full(
        G_MENU_MODEL(root_menu),
        GTK_POPOVER_MENU_NESTED);
    g_object_unref(root_menu);

    // Parent to scrolled_window_ (outside GtkColumnView's virtual viewport)
    // so the popover measures cleanly without a spurious scrollbar.
    graphene_point_t const src_pt = {static_cast<float>(x), static_cast<float>(y)};
    graphene_point_t dst_pt = src_pt;
    if(!gtk_widget_compute_point(column_view_, scrolled_window_, &src_pt, &dst_pt)) {
      dst_pt = src_pt;
    }

    gtk_widget_set_parent(popover, scrolled_window_);
    gtk_widget_set_halign(popover, GTK_ALIGN_START);
    GdkRectangle rect = {
        static_cast<int>(dst_pt.x),
        static_cast<int>(dst_pt.y),
        1,
        1};
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &rect);
    gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
    g_signal_connect(
        popover,
        "closed",
        G_CALLBACK(+[](GtkPopover* p, gpointer) {
          g_object_ref(p);
          g_idle_add(
              +[](gpointer data) -> gboolean {
                auto* w = GTK_WIDGET(data);
                if(gtk_widget_get_parent(w)) {
                  gtk_widget_unparent(w);
                }
                g_object_unref(w);
                return G_SOURCE_REMOVE;
              },
              p);
        }),
        nullptr);
    gtk_popover_popup(GTK_POPOVER(popover));
  }

  std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(
      true);

  FissionRowModel* model_ = nullptr;
  GtkMultiSelection* selection_ = nullptr;
  GtkWidget* column_view_ = nullptr;
  GtkWidget* scrolled_window_ = nullptr;

  GIcon* folder_icon_ = nullptr;
  GIcon* generic_file_icon_ = nullptr;
  std::unordered_map<std::string, GIcon*> extension_icons_;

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
  bool updating_sort_ = false;
  bool updating_selection_ = false;
  bool drag_icon_is_dir_ = false;

  guint cache_hint_idle_id_ = 0;
  std::vector<BoundCell> bound_items_;

  std::function<void(fsdb::RecordAttribute)> column_click_handler_;
  std::function<void()> column_layout_changed_handler_;
  std::function<void()> selection_changed_handler_;
};

// ----------------------------------------------------------------------------
// RecordViewCacheProvider integration
// ----------------------------------------------------------------------------

// NOLINTNEXTLINE(performance-unnecessary-value-param)
void RecordViewCacheProvider::Post(std::function<void()> f) {
  static_cast<RecordListView*>(this)->impl_->Post(std::move(f));
}

void RecordViewCacheProvider::RowsUpdated() {
  static_cast<RecordListView*>(this)->impl_->RefreshBoundRows();
}

// ----------------------------------------------------------------------------
// RecordListView public C++ API
// ----------------------------------------------------------------------------

RecordListView::RecordListView()
    : impl_(std::make_unique<Impl>(this)) {
}

RecordListView::~RecordListView() = default;

void* RecordListView::NativeWidget() const {
  return impl_->NativeWidget();
}

void RecordListView::Shutdown() {
  impl_->Shutdown();
}

void RecordListView::SetDatabaseOperator(DatabaseOperator* db_operator) {
  impl_->SetDatabaseOperator(db_operator);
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

void RecordListView::SetColumnLayout(fission::ui::RecordListLayout const& layout) {
  impl_->SetColumnLayout(layout);
}

fission::ui::RecordListLayout RecordListView::GetColumnLayout() const {
  return impl_->GetColumnLayout();
}

void RecordListView::SetSizeScale(ByteSizeScale scale) {
  impl_->SetSizeScale(scale);
}

bool RecordListView::ShowSortIndicatorFor(fsdb::RecordAttribute attribute, bool ascending) {
  return impl_->ShowSortIndicatorFor(attribute, ascending);
}

void RecordListView::SetColumnClickHandler(
    std::function<void(fsdb::RecordAttribute)> handler) {
  impl_->SetColumnClickHandler(std::move(handler));
}

void RecordListView::SetColumnLayoutChangedHandler(std::function<void()> handler) {
  impl_->SetColumnLayoutChangedHandler(std::move(handler));
}

void RecordListView::SetSelectionChangedHandler(std::function<void()> handler) {
  impl_->SetSelectionChangedHandler(std::move(handler));
}
