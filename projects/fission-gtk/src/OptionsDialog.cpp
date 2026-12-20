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
#include "OptionsDialog.hpp"

#include <gtk/gtk.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <numeric>
#include <string>
#include <vector>

#include "fission/ui/Formatting.hpp"
#include "fission/ui/StatusFormatting.hpp"

namespace {

using fission::ui::ByteSizeScale;

std::string StoreDateTip(char const* date) {
  return std::string("Store the ") + date +
         " date of every file and folder.\n"
         "Uses 8 bytes per file or folder.";
}

std::string FastSortDateTip(char const* date) {
  return std::string("Keep every file and folder in order of ") + date +
         " date, so that sorting by it is immediate.\n"
         "Uses 4 bytes per file or folder, and needs the " +
         date + " date stored: 12 bytes per file or folder in all.";
}

char const* VolumeIconName(VolumeInformation const& volume) {
  switch(volume.kind()) {
    case VolumeKind::Internal:
      return "drive-harddisk";
    case VolumeKind::External:
      return (volume.flags() & VolumeFlags::ReadOnly) ? "drive-optical"
                                                      : "drive-removable-media";
    case VolumeKind::Network:
      return "folder-remote";
    case VolumeKind::CloudStorage:
      return "folder";
  }
  return "drive-harddisk";
}

std::string CanonicalKeyFromGdkKeyval(guint keyval) {
  guint const upper = gdk_keyval_to_upper(keyval);
  if(upper >= GDK_KEY_A && upper <= GDK_KEY_Z) {
    return std::string(1, static_cast<char>('A' + (upper - GDK_KEY_A)));
  }
  if(keyval >= GDK_KEY_0 && keyval <= GDK_KEY_9) {
    return std::string(1, static_cast<char>('0' + (keyval - GDK_KEY_0)));
  }
  if(keyval >= GDK_KEY_F1 && keyval <= GDK_KEY_F12) {
    return "F" + std::to_string(keyval - GDK_KEY_F1 + 1);
  }
  switch(keyval) {
    case GDK_KEY_space: return "Space";
    case GDK_KEY_Tab:
    case GDK_KEY_ISO_Left_Tab: return "Tab";
    case GDK_KEY_Return: return "Enter";
    case GDK_KEY_BackSpace: return "Backspace";
    case GDK_KEY_Delete: return "Delete";
    case GDK_KEY_Insert: return "Insert";
    case GDK_KEY_Home: return "Home";
    case GDK_KEY_End: return "End";
    case GDK_KEY_Page_Up: return "PageUp";
    case GDK_KEY_Page_Down: return "PageDown";
    case GDK_KEY_Up: return "Up";
    case GDK_KEY_Down: return "Down";
    case GDK_KEY_Left: return "Left";
    case GDK_KEY_Right: return "Right";
    case GDK_KEY_minus: return "-";
    case GDK_KEY_equal: return "=";
    case GDK_KEY_bracketleft: return "[";
    case GDK_KEY_bracketright: return "]";
    case GDK_KEY_backslash: return "\\";
    case GDK_KEY_semicolon: return ";";
    case GDK_KEY_apostrophe: return "'";
    case GDK_KEY_comma: return ",";
    case GDK_KEY_period: return ".";
    case GDK_KEY_slash: return "/";
    case GDK_KEY_grave: return "`";
    default: return {};
  }
}

} // namespace

class OptionsDialog::Impl {
 public:
  Impl() {
    fast_sort_boxes_.fill(nullptr);
  }

  void SetVolumeInfo(
      std::span<VolumeInformation const> system_volumes,
      std::span<VolumeInformation const> selected_volumes) {
    known_volumes_ = system_volumes;
    volume_order_ = fission::ui::OrderVolumesByKind(system_volumes);

    volume_checked_.assign(system_volumes.size(), false);
    for(std::size_t i = 0; i < system_volumes.size(); ++i) {
      if(std::ranges::find(selected_volumes, system_volumes[i]) !=
         selected_volumes.end()) {
        volume_checked_[i] = true;
      }
    }
  }

  std::vector<VolumeInformation> GetCheckedVolumes() const {
    std::vector<VolumeInformation> result;
    for(std::size_t i = 0; i < known_volumes_.size(); ++i) {
      if(volume_checked_[i]) {
        result.push_back(known_volumes_[i]);
      }
    }
    return result;
  }

  void SetIndexSettings(
      fission::ui::IndexSettings const& settings,
      std::uint64_t files,
      std::uint64_t directories) {
    index_settings_ = settings.normalised();
    files_ = files;
    directories_ = directories;
  }

  fission::ui::IndexSettings GetIndexSettings() const {
    return index_settings_;
  }

  bool RescanRequested() const {
    return rescan_requested_;
  }

  bool ResetColumnsRequested() const {
    return reset_columns_;
  }

  void SetSizeScale(ByteSizeScale scale) {
    size_scale_ = scale;
  }

  ByteSizeScale GetSizeScale() const {
    return size_scale_;
  }

  void SetShowTrayIcon(bool show) {
    show_tray_icon_ = show;
  }

  bool GetShowTrayIcon() const {
    return show_tray_icon_;
  }

  void SetCloseToTray(bool close_to_tray) {
    close_to_tray_ = close_to_tray;
  }

  bool GetCloseToTray() const {
    return close_to_tray_;
  }

  void SetToggleHotkey(fission::ui::Hotkey const& hotkey) {
    toggle_hotkey_ = hotkey;
  }

  fission::ui::Hotkey GetToggleHotkey() const {
    return toggle_hotkey_;
  }

  bool ShowModal(GtkWindow* parent) {
    accepted_ = false;
    window_ = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window_), "Preferences");
    gtk_window_set_modal(GTK_WINDOW(window_), TRUE);
    if(parent) {
      gtk_window_set_transient_for(GTK_WINDOW(window_), parent);
    }
    gtk_window_set_default_size(GTK_WINDOW(window_), 620, 420);

    BuildUI();

    loop_ = g_main_loop_new(nullptr, FALSE);
    gtk_window_present(GTK_WINDOW(window_));
    g_main_loop_run(loop_);
    g_main_loop_unref(loop_);
    loop_ = nullptr;

    if(accepted_) {
      index_settings_ = ReadIndexControls().normalised();
      guint const sel = gtk_drop_down_get_selected(
          GTK_DROP_DOWN(size_scale_dropdown_));
      size_scale_ = (sel == static_cast<guint>(ByteSizeScale::LargestUnit))
                        ? ByteSizeScale::LargestUnit
                        : ByteSizeScale::Kibibytes;
      show_tray_icon_ =
          gtk_check_button_get_active(GTK_CHECK_BUTTON(show_tray_box_)) != FALSE;
      close_to_tray_ =
          gtk_check_button_get_active(GTK_CHECK_BUTTON(close_to_tray_box_)) != FALSE;
    }

    gtk_window_destroy(GTK_WINDOW(window_));
    window_ = nullptr;
    return accepted_;
  }

 private:
  void BuildUI() {
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 10);
    gtk_widget_set_margin_bottom(root, 10);
    gtk_widget_set_margin_start(root, 10);
    gtk_widget_set_margin_end(root, 10);

    GtkWidget* notebook = gtk_notebook_new();
    gtk_widget_set_vexpand(notebook, TRUE);
    gtk_notebook_append_page(
        GTK_NOTEBOOK(notebook),
        CreateGeneralPage(),
        gtk_label_new("General"));
    gtk_notebook_append_page(
        GTK_NOTEBOOK(notebook),
        CreateVolumesPage(),
        gtk_label_new("Volumes"));
    gtk_notebook_append_page(
        GTK_NOTEBOOK(notebook),
        CreateIndexesPage(),
        gtk_label_new("Indexes"));
    gtk_notebook_append_page(
        GTK_NOTEBOOK(notebook),
        CreateViewPage(),
        gtk_label_new("View"));
    gtk_box_append(GTK_BOX(root), notebook);

    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);

    GtkWidget* cancel_btn = gtk_button_new_with_label("Cancel");
    g_signal_connect(
        cancel_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton* /*b*/, gpointer d) {
          static_cast<Impl*>(d)->Finish(false);
        }),
        this);

    GtkWidget* ok_btn = gtk_button_new_with_label("OK");
    gtk_widget_add_css_class(ok_btn, "suggested-action");
    g_signal_connect(
        ok_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton* /*b*/, gpointer d) {
          static_cast<Impl*>(d)->Finish(true);
        }),
        this);

    gtk_box_append(GTK_BOX(buttons), cancel_btn);
    gtk_box_append(GTK_BOX(buttons), ok_btn);
    gtk_box_append(GTK_BOX(root), buttons);

    gtk_window_set_child(GTK_WINDOW(window_), root);
    gtk_window_set_default_widget(GTK_WINDOW(window_), ok_btn);

    g_signal_connect(
        window_,
        "close-request",
        G_CALLBACK(+[](GtkWindow* /*w*/, gpointer d) -> gboolean {
          static_cast<Impl*>(d)->Finish(false);
          return TRUE;
        }),
        this);

    GtkEventController* key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(
        key,
        "key-pressed",
        G_CALLBACK(
            +[](GtkEventControllerKey* /*c*/,
                guint keyval,
                guint /*keycode*/,
                GdkModifierType state,
                gpointer d) -> gboolean {
              return static_cast<Impl*>(d)->OnDialogKeyPressed(keyval, state);
            }),
        this);
    gtk_widget_add_controller(window_, key);
  }

  gboolean OnDialogKeyPressed(guint keyval, GdkModifierType state) {
    if(hotkey_recording_) {
      if(keyval == GDK_KEY_Escape) {
        SetHotkeyRecording(false);
        return TRUE;
      }
      bool const ctrl = (state & GDK_CONTROL_MASK) != 0;
      bool const alt = (state & GDK_ALT_MASK) != 0;
      bool const shift = (state & GDK_SHIFT_MASK) != 0;
      bool const super = (state & GDK_SUPER_MASK) != 0;
      if(!ctrl && !alt && !shift && !super) {
        if(keyval == GDK_KEY_BackSpace || keyval == GDK_KEY_Delete) {
          toggle_hotkey_ = {};
          SetHotkeyRecording(false);
        }
        return TRUE;
      }
      std::string key = CanonicalKeyFromGdkKeyval(keyval);
      if(!key.empty()) {
        toggle_hotkey_.ctrl = ctrl;
        toggle_hotkey_.alt = alt;
        toggle_hotkey_.shift = shift;
        toggle_hotkey_.super = super;
        toggle_hotkey_.key = std::move(key);
        SetHotkeyRecording(false);
      }
      return TRUE;
    }
    if(keyval == GDK_KEY_Escape) {
      Finish(false);
      return TRUE;
    }
    return FALSE;
  }

  void SetHotkeyRecording(bool recording) {
    hotkey_recording_ = recording;
    if(hotkey_button_) {
      gtk_toggle_button_set_active(
          GTK_TOGGLE_BUTTON(hotkey_button_),
          recording ? TRUE : FALSE);
      if(recording) {
        gtk_button_set_label(GTK_BUTTON(hotkey_button_), "Press shortcut\u2026");
      }
      else {
        gtk_button_set_label(
            GTK_BUTTON(hotkey_button_),
            toggle_hotkey_.FormatForDisplay(false).c_str());
      }
    }
  }

  GtkWidget* CreateGeneralPage() {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(page, 14);
    gtk_widget_set_margin_bottom(page, 14);
    gtk_widget_set_margin_start(page, 14);
    gtk_widget_set_margin_end(page, 14);

    show_tray_box_ = gtk_check_button_new_with_label("Show system tray icon");
    gtk_check_button_set_active(
        GTK_CHECK_BUTTON(show_tray_box_),
        show_tray_icon_ ? TRUE : FALSE);
    g_signal_connect(
        show_tray_box_,
        "toggled",
        G_CALLBACK(+[](GtkCheckButton* btn, gpointer data) {
          auto* self = static_cast<Impl*>(data);
          gtk_widget_set_sensitive(
              self->close_to_tray_box_,
              gtk_check_button_get_active(btn));
        }),
        this);
    gtk_box_append(GTK_BOX(page), show_tray_box_);

    close_to_tray_box_ = gtk_check_button_new_with_label(
        "Keep running in background when window is closed");
    gtk_widget_set_margin_start(close_to_tray_box_, 20);
    gtk_check_button_set_active(
        GTK_CHECK_BUTTON(close_to_tray_box_),
        close_to_tray_ ? TRUE : FALSE);
    gtk_widget_set_sensitive(close_to_tray_box_, show_tray_icon_ ? TRUE : FALSE);
    gtk_box_append(GTK_BOX(page), close_to_tray_box_);

    GtkWidget* hk_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_top(hk_row, 12);

    GtkWidget* hk_label = gtk_label_new("Toggle window hotkey:");
    gtk_box_append(GTK_BOX(hk_row), hk_label);

    hotkey_button_ = gtk_toggle_button_new_with_label(
        toggle_hotkey_.FormatForDisplay(false).c_str());
    gtk_widget_set_size_request(hotkey_button_, 170, -1);
    g_signal_connect(
        hotkey_button_,
        "toggled",
        G_CALLBACK(+[](GtkToggleButton* btn, gpointer data) {
          auto* self = static_cast<Impl*>(data);
          bool const active = gtk_toggle_button_get_active(btn) != FALSE;
          if(active != self->hotkey_recording_) {
            self->SetHotkeyRecording(active);
          }
        }),
        this);
    gtk_box_append(GTK_BOX(hk_row), hotkey_button_);

    GtkWidget* clear_btn = gtk_button_new_with_label("Clear");
    g_signal_connect(
        clear_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton* /*b*/, gpointer data) {
          auto* self = static_cast<Impl*>(data);
          self->toggle_hotkey_ = {};
          self->SetHotkeyRecording(false);
        }),
        this);
    gtk_box_append(GTK_BOX(hk_row), clear_btn);

    gtk_box_append(GTK_BOX(page), hk_row);

    GtkWidget* hint = gtk_label_new(
        "Click the button and press a key combination with at least one "
        "modifier (for example Ctrl+Alt+Space). Press Escape to cancel.");
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
    gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_box_append(GTK_BOX(page), hint);

    return page;
  }

  GtkWidget* CreateVolumesPage() {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(page, 10);
    gtk_widget_set_margin_bottom(page, 10);
    gtk_widget_set_margin_start(page, 10);
    gtk_widget_set_margin_end(page, 10);

    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_widget_set_hexpand(scroll, TRUE);
    gtk_widget_set_vexpand(scroll, TRUE);

    GtkWidget* list_box = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list_box), GTK_SELECTION_NONE);

    // Header row
    GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_top(hdr, 4);
    gtk_widget_set_margin_bottom(hdr, 4);
    gtk_widget_set_margin_start(hdr, 36);
    auto add_hdr = [&](char const* title, int width) {
      GtkWidget* lbl = gtk_label_new(title);
      gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
      gtk_widget_set_size_request(lbl, width, -1);
      gtk_box_append(GTK_BOX(hdr), lbl);
    };
    add_hdr("Name", 170);
    add_hdr("Kind", 110);
    add_hdr("Path", 200);
    gtk_list_box_append(GTK_LIST_BOX(list_box), hdr);

    for(std::size_t const vol_idx : volume_order_) {
      auto const& volume = known_volumes_[vol_idx];
      GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
      gtk_widget_set_margin_top(row, 3);
      gtk_widget_set_margin_bottom(row, 3);
      gtk_widget_set_margin_start(row, 6);

      GtkWidget* check = gtk_check_button_new();
      gtk_check_button_set_active(
          GTK_CHECK_BUTTON(check),
          volume_checked_[vol_idx] ? TRUE : FALSE);
      struct VolCb {
        Impl* self;
        std::size_t idx;
      };
      auto* cb = new VolCb{this, vol_idx};
      g_signal_connect_data(
          check,
          "toggled",
          G_CALLBACK(+[](GtkCheckButton* btn, gpointer data) {
            auto* v = static_cast<VolCb*>(data);
            v->self->volume_checked_[v->idx] = gtk_check_button_get_active(btn) !=
                                               FALSE;
          }),
          cb,
          [](gpointer data, GClosure*) { delete static_cast<VolCb*>(data); },
          static_cast<GConnectFlags>(0));
      gtk_box_append(GTK_BOX(row), check);

      GtkWidget* icon = gtk_image_new_from_icon_name(VolumeIconName(volume));
      gtk_image_set_pixel_size(GTK_IMAGE(icon), 16);
      gtk_box_append(GTK_BOX(row), icon);

      GtkWidget* name_lbl = gtk_label_new(volume.name().c_str());
      gtk_label_set_xalign(GTK_LABEL(name_lbl), 0.0f);
      gtk_label_set_ellipsize(GTK_LABEL(name_lbl), PANGO_ELLIPSIZE_END);
      gtk_widget_set_size_request(name_lbl, 150, -1);
      gtk_box_append(GTK_BOX(row), name_lbl);

      GtkWidget* kind_lbl = gtk_label_new(
          fission::ui::VolumeKindLabel(volume.kind()));
      gtk_label_set_xalign(GTK_LABEL(kind_lbl), 0.0f);
      gtk_widget_set_size_request(kind_lbl, 110, -1);
      gtk_box_append(GTK_BOX(row), kind_lbl);

      GtkWidget* path_lbl = gtk_label_new(volume.mount_point().c_str());
      gtk_label_set_xalign(GTK_LABEL(path_lbl), 0.0f);
      gtk_label_set_ellipsize(GTK_LABEL(path_lbl), PANGO_ELLIPSIZE_END);
      gtk_widget_set_hexpand(path_lbl, TRUE);
      gtk_box_append(GTK_BOX(row), path_lbl);

      gtk_list_box_append(GTK_LIST_BOX(list_box), row);
    }

    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list_box);
    gtk_box_append(GTK_BOX(page), scroll);

    GtkWidget* note = gtk_label_new(
        "Internal volumes are indexed unless you untick them. External "
        "volumes, network shares and cloud storage are only indexed if you "
        "tick them. Network shares only show changes made on this computer "
        "until they're scanned again.");
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_widget_add_css_class(note, "dim-label");
    gtk_box_append(GTK_BOX(page), note);

    return page;
  }

  GtkWidget* CreateIndexesPage() {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(page, 12);
    gtk_widget_set_margin_bottom(page, 12);
    gtk_widget_set_margin_start(page, 12);
    gtk_widget_set_margin_end(page, 12);

    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 20);

    GtkWidget* store_hdr = gtk_label_new("Store");
    GtkWidget* sort_hdr = gtk_label_new("Fast sort");
    gtk_grid_attach(GTK_GRID(grid), store_hdr, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), sort_hdr, 2, 0, 1, 1);

    auto make_label = [&](int row, char const* text, std::string const& tip) {
      GtkWidget* lbl = gtk_label_new(text);
      gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
      gtk_widget_set_tooltip_text(lbl, tip.c_str());
      gtk_grid_attach(GTK_GRID(grid), lbl, 0, row, 1, 1);
    };
    auto make_box = [&](int col, int row, std::string const& tip) {
      GtkWidget* box = gtk_check_button_new();
      gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
      gtk_widget_set_tooltip_text(box, tip.c_str());
      g_signal_connect(
          box,
          "toggled",
          G_CALLBACK(+[](GtkCheckButton* btn, gpointer d) {
            static_cast<Impl*>(d)->OnIndexOptionChanged(GTK_WIDGET(btn));
          }),
          this);
      gtk_grid_attach(GTK_GRID(grid), box, col, row, 1, 1);
      return box;
    };
    auto fast_sort_index = [](fsdb::RecordAttribute attr) {
      auto const it = std::ranges::find(fission::ui::kFastSortAttributes, attr);
      return static_cast<std::size_t>(
          it - fission::ui::kFastSortAttributes.begin());
    };

    std::string const name_tip =
        "Names are always stored.\n"
        "A fast sort keeps every file and folder in name order, so that "
        "sorting by name is immediate. It uses 4 bytes per file or folder.";
    make_label(1, "Name", name_tip);
    GtkWidget* name_store = gtk_check_button_new();
    gtk_widget_set_halign(name_store, GTK_ALIGN_CENTER);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(name_store), TRUE);
    gtk_widget_set_sensitive(name_store, FALSE);
    gtk_widget_set_tooltip_text(name_store, name_tip.c_str());
    gtk_grid_attach(GTK_GRID(grid), name_store, 1, 1, 1, 1);
    fast_sort_boxes_[fast_sort_index(fsdb::RecordAttribute::Name)] =
        make_box(2, 1, name_tip);

    std::string const file_size_tip =
        "Store the size of every file.\nUses 8 bytes per file.";
    std::string const size_sort_tip =
        "Keep every file and folder in size order, so that sorting by size is "
        "immediate.\n"
        "Uses 4 bytes per file or folder, and needs file sizes stored: 12 "
        "bytes per file in all. Without folder sizes, folders sort before "
        "files.";
    make_label(2, "File size", file_size_tip);
    file_size_box_ = make_box(1, 2, file_size_tip);
    fast_sort_boxes_[fast_sort_index(fsdb::RecordAttribute::Size)] =
        make_box(2, 2, size_sort_tip);

    std::string const dir_size_tip =
        "Store the total size of the files below every folder.\n"
        "Uses 8 bytes per folder, and needs file sizes stored. Folder sizes "
        "are calculated from the file sizes, which takes extra time after "
        "scanning and when files change.";
    make_label(3, "Folder size", dir_size_tip);
    directory_size_box_ = make_box(1, 3, dir_size_tip);

    auto add_date = [&](int row,
                        char const* label,
                        char const* kind,
                        GtkWidget*& store_box,
                        fsdb::RecordAttribute attr) {
      std::string const store_tip = StoreDateTip(kind);
      std::string const sort_tip = FastSortDateTip(kind);
      make_label(row, label, store_tip);
      store_box = make_box(1, row, store_tip);
      fast_sort_boxes_[fast_sort_index(attr)] = make_box(2, row, sort_tip);
    };
    add_date(
        4,
        "Date modified",
        "modified",
        modified_date_box_,
        fsdb::RecordAttribute::ModifiedDate);
    add_date(
        5,
        "Date created",
        "created",
        created_date_box_,
        fsdb::RecordAttribute::CreatedDate);
    add_date(
        6,
        "Date accessed",
        "accessed",
        accessed_date_box_,
        fsdb::RecordAttribute::AccessedDate);

    gtk_box_append(GTK_BOX(page), grid);

    memory_estimate_label_ = gtk_label_new("");
    gtk_label_set_wrap(GTK_LABEL(memory_estimate_label_), TRUE);
    gtk_label_set_xalign(GTK_LABEL(memory_estimate_label_), 0.0f);
    gtk_box_append(GTK_BOX(page), memory_estimate_label_);

    GtkWidget* notes = gtk_label_new(
        "Without a fast sort, results are sorted when you sort by the "
        "column, which takes longer the more results there are.\n"
        "Storing something new rescans the selected volumes. Removing "
        "things and changing fast sorts doesn't.");
    gtk_label_set_wrap(GTK_LABEL(notes), TRUE);
    gtk_label_set_xalign(GTK_LABEL(notes), 0.0f);
    gtk_widget_add_css_class(notes, "dim-label");
    gtk_box_append(GTK_BOX(page), notes);

    GtkWidget* rescan_btn = gtk_button_new_with_label("Rescan Now");
    gtk_widget_set_halign(rescan_btn, GTK_ALIGN_START);
    gtk_widget_set_tooltip_text(
        rescan_btn,
        "Rebuild the index from scratch for the selected volumes when you "
        "press OK.");
    g_signal_connect(
        rescan_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton* btn, gpointer d) {
          auto* self = static_cast<Impl*>(d);
          self->rescan_requested_ = true;
          gtk_button_set_label(btn, "Index Will Be Rescanned");
          gtk_widget_set_sensitive(GTK_WIDGET(btn), FALSE);
        }),
        this);
    gtk_box_append(GTK_BOX(page), rescan_btn);

    ApplyIndexSettingsToControls(index_settings_);
    return page;
  }

  GtkWidget* CreateViewPage() {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(page, 12);
    gtk_widget_set_margin_bottom(page, 12);
    gtk_widget_set_margin_start(page, 12);
    gtk_widget_set_margin_end(page, 12);

    GtkWidget* text = gtk_label_new(
        "Right-click a column heading in the results to show, hide or "
        "arrange the columns.");
    gtk_label_set_wrap(GTK_LABEL(text), TRUE);
    gtk_label_set_xalign(GTK_LABEL(text), 0.0f);
    gtk_box_append(GTK_BOX(page), text);

    GtkWidget* reset_btn = gtk_button_new_with_label("Reset Columns");
    gtk_widget_set_halign(reset_btn, GTK_ALIGN_START);
    gtk_widget_set_tooltip_text(
        reset_btn,
        "Show every column again, in the default order and widths, when you "
        "press OK.");
    g_signal_connect(
        reset_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton* btn, gpointer d) {
          auto* self = static_cast<Impl*>(d);
          self->reset_columns_ = true;
          gtk_button_set_label(btn, "Columns Will Be Reset");
          gtk_widget_set_sensitive(GTK_WIDGET(btn), FALSE);
        }),
        this);
    gtk_box_append(GTK_BOX(page), reset_btn);

    GtkWidget* size_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(size_row), gtk_label_new("Show sizes:"));
    char const* const choices[] = {
        "In KiB, so that they line up",
        "In KiB, MiB or GiB, whichever fits",
        nullptr,
    };
    size_scale_dropdown_ = gtk_drop_down_new_from_strings(choices);
    gtk_drop_down_set_selected(
        GTK_DROP_DOWN(size_scale_dropdown_),
        static_cast<guint>(size_scale_));
    gtk_box_append(GTK_BOX(size_row), size_scale_dropdown_);
    gtk_box_append(GTK_BOX(page), size_row);

    return page;
  }

  fission::ui::IndexSettings ReadIndexControls() const {
    auto checked = [](GtkWidget* box) {
      return gtk_check_button_get_active(GTK_CHECK_BUTTON(box)) != FALSE;
    };
    fission::ui::IndexSettings s;
    s.file_size = checked(file_size_box_);
    s.directory_size = checked(directory_size_box_);
    s.modified_date = checked(modified_date_box_);
    s.created_date = checked(created_date_box_);
    s.accessed_date = checked(accessed_date_box_);
    for(std::size_t i = 0; i < fast_sort_boxes_.size(); ++i) {
      s.set_fast_sort(
          fission::ui::kFastSortAttributes[i],
          checked(fast_sort_boxes_[i]));
    }
    return s;
  }

  void ApplyIndexSettingsToControls(fission::ui::IndexSettings const& settings) {
    updating_index_ = true;
    auto set = [](GtkWidget* box, bool val) {
      gtk_check_button_set_active(GTK_CHECK_BUTTON(box), val ? TRUE : FALSE);
    };
    set(file_size_box_, settings.file_size);
    set(directory_size_box_, settings.directory_size);
    set(modified_date_box_, settings.modified_date);
    set(created_date_box_, settings.created_date);
    set(accessed_date_box_, settings.accessed_date);
    for(std::size_t i = 0; i < fast_sort_boxes_.size(); ++i) {
      set(fast_sort_boxes_[i],
          settings.fast_sorts(fission::ui::kFastSortAttributes[i]));
    }
    updating_index_ = false;
    UpdateMemoryEstimate();
  }

  void OnIndexOptionChanged(GtkWidget* source) {
    if(updating_index_) {
      return;
    }
    auto s = ReadIndexControls();
    bool const is_checked = gtk_check_button_get_active(GTK_CHECK_BUTTON(source)) !=
                            FALSE;
    if(!is_checked) {
      if(source == file_size_box_) {
        s.directory_size = false;
        s.fast_size_sort = false;
      }
      else if(source == modified_date_box_) {
        s.fast_modified_sort = false;
      }
      else if(source == created_date_box_) {
        s.fast_created_sort = false;
      }
      else if(source == accessed_date_box_) {
        s.fast_accessed_sort = false;
      }
    }
    ApplyIndexSettingsToControls(s.normalised());
  }

  void UpdateMemoryEstimate() {
    std::string const text = fission::ui::FormatIndexMemoryEstimate(
        ReadIndexControls(),
        files_,
        directories_);
    gtk_label_set_text(GTK_LABEL(memory_estimate_label_), text.c_str());
  }

  void Finish(bool accepted) {
    accepted_ = accepted;
    if(loop_ && g_main_loop_is_running(loop_)) {
      g_main_loop_quit(loop_);
    }
  }

  GtkWidget* window_ = nullptr;
  GMainLoop* loop_ = nullptr;
  bool accepted_ = false;
  bool updating_index_ = false;

  // General
  GtkWidget* show_tray_box_ = nullptr;
  GtkWidget* close_to_tray_box_ = nullptr;
  GtkWidget* hotkey_button_ = nullptr;
  bool show_tray_icon_ = true;
  bool close_to_tray_ = true;
  bool hotkey_recording_ = false;
  fission::ui::Hotkey toggle_hotkey_;

  // Volumes
  std::span<VolumeInformation const> known_volumes_;
  std::vector<std::size_t> volume_order_;
  std::vector<bool> volume_checked_;

  // Indexes
  GtkWidget* file_size_box_ = nullptr;
  GtkWidget* directory_size_box_ = nullptr;
  GtkWidget* modified_date_box_ = nullptr;
  GtkWidget* created_date_box_ = nullptr;
  GtkWidget* accessed_date_box_ = nullptr;
  std::array<GtkWidget*, fission::ui::kFastSortAttributes.size()> fast_sort_boxes_{};
  GtkWidget* memory_estimate_label_ = nullptr;
  fission::ui::IndexSettings index_settings_;
  std::uint64_t files_ = 0;
  std::uint64_t directories_ = 0;

  // View
  bool rescan_requested_ = false;
  bool reset_columns_ = false;
  GtkWidget* size_scale_dropdown_ = nullptr;
  ByteSizeScale size_scale_ = ByteSizeScale::Kibibytes;
};

// ----------------------------------------------------------------------------
// OptionsDialog public C++ API
// ----------------------------------------------------------------------------

OptionsDialog::OptionsDialog()
    : impl_(std::make_unique<Impl>()) {
}

OptionsDialog::~OptionsDialog() = default;

void OptionsDialog::SetVolumeInfo(
    std::span<VolumeInformation const> system_volumes,
    std::span<VolumeInformation const> selected_volumes) {
  impl_->SetVolumeInfo(system_volumes, selected_volumes);
}

std::vector<VolumeInformation> OptionsDialog::GetCheckedVolumes() const {
  return impl_->GetCheckedVolumes();
}

void OptionsDialog::SetIndexSettings(
    fission::ui::IndexSettings const& settings,
    std::uint64_t files,
    std::uint64_t directories) {
  impl_->SetIndexSettings(settings, files, directories);
}

fission::ui::IndexSettings OptionsDialog::GetIndexSettings() const {
  return impl_->GetIndexSettings();
}

bool OptionsDialog::RescanRequested() const {
  return impl_->RescanRequested();
}

bool OptionsDialog::ResetColumnsRequested() const {
  return impl_->ResetColumnsRequested();
}

void OptionsDialog::SetSizeScale(ByteSizeScale scale) {
  impl_->SetSizeScale(scale);
}

ByteSizeScale OptionsDialog::GetSizeScale() const {
  return impl_->GetSizeScale();
}

void OptionsDialog::SetShowTrayIcon(bool show) {
  impl_->SetShowTrayIcon(show);
}

bool OptionsDialog::GetShowTrayIcon() const {
  return impl_->GetShowTrayIcon();
}

void OptionsDialog::SetCloseToTray(bool close_to_tray) {
  impl_->SetCloseToTray(close_to_tray);
}

bool OptionsDialog::GetCloseToTray() const {
  return impl_->GetCloseToTray();
}

void OptionsDialog::SetToggleHotkey(fission::ui::Hotkey const& hotkey) {
  impl_->SetToggleHotkey(hotkey);
}

fission::ui::Hotkey OptionsDialog::GetToggleHotkey() const {
  return impl_->GetToggleHotkey();
}

bool OptionsDialog::ShowModal(void* parent_window) {
  return impl_->ShowModal(GTK_WINDOW(parent_window));
}
