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
#include "MainWindow.hpp"

#include <gtk/gtk.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include <boost/filesystem/operations.hpp>
#include <boost/system/error_code.hpp>

#include "OptionsDialog.hpp"
#include "RecordListView.hpp"
#include "absl/log/log.h"
#include "fission/ui/AppSettings.hpp"
#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/GlobalHotkey.hpp"
#include "fission/ui/LogWindowSink.hpp"
#include "fission/ui/ProcessMemory.hpp"
#include "fission/ui/SessionLog.hpp"
#include "fission/ui/StatusFormatting.hpp"
#include "fission/ui/TrayIcon.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/SynchronisedDatabase.hpp"

namespace {

constexpr guint kMemoryUpdateIntervalMs = 2000;

GtkWidget* MakeStatusLabel(float xalign, int min_width_chars) {
  GtkWidget* lbl = gtk_label_new("");
  gtk_label_set_xalign(GTK_LABEL(lbl), xalign);
  gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
  if(min_width_chars > 0) {
    gtk_label_set_width_chars(GTK_LABEL(lbl), min_width_chars);
  }
  gtk_widget_add_css_class(lbl, "caption");
  return lbl;
}

} // namespace

class MainWindow::Impl {
 public:
  Impl(MainWindow* owner, GtkApplication* app)
      : owner_(owner)
      , app_(app)
      , settings_(fission::ui::AppSettings::Load()) {
    filter_options_.files = true;
    filter_options_.directories = true;
    filter_options_.paths = true;
    filter_options_.case_sensitive = false;
    filter_options_.regex = false;

    window_ = gtk_application_window_new(app_);
    gtk_window_set_title(GTK_WINDOW(window_), "Fission");
    gtk_window_set_icon_name(GTK_WINDOW(window_), "fission");

    if(settings_.window_bounds) {
      gtk_window_set_default_size(
          GTK_WINDOW(window_),
          settings_.window_bounds->width,
          settings_.window_bounds->height);
      if(settings_.window_bounds->maximized) {
        gtk_window_maximize(GTK_WINDOW(window_));
      }
    }
    else {
      gtk_window_set_default_size(GTK_WINDOW(window_), 960, 540);
    }

    RegisterActions();
    BuildUI();

    g_signal_connect(
        window_,
        "close-request",
        G_CALLBACK(+[](GtkWindow* /*w*/, gpointer data) -> gboolean {
          return static_cast<Impl*>(data)->OnCloseRequest();
        }),
        this);

    db_operator_ = DatabaseOperator::create();
    session_ = std::make_unique<FissionSession>(
        owner_,
        db_operator_.get(),
        fission::ui::DefaultDatabasePath());

    record_list_->SetDatabaseOperator(db_operator_.get());
    record_list_->SetColumnLayout(settings_.columns);
    record_list_->SetSizeScale(settings_.size_scale);
    record_list_->ShowSortIndicatorFor(
        session_->GetSortColumn(),
        session_->IsSortAscending());

    record_list_->SetColumnClickHandler([this](fsdb::RecordAttribute attr) {
      if(session_) {
        session_->SortBy(attr);
      }
    });
    record_list_->SetColumnLayoutChangedHandler([this] {
      settings_.columns = record_list_->GetColumnLayout();
      settings_.Save();
    });
    record_list_->SetSelectionChangedHandler([this] { UpdateStatusSelection(); });

    log_sink_ = std::make_unique<fission::ui::LogWindowSink>([this](std::string line) {
      Post([this, text = std::move(line)] {
        GtkTextBuffer* buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_text_view_));
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(buf, &end);
        gtk_text_buffer_insert(buf, &end, text.data(), static_cast<gint>(text.size()));
        gtk_text_buffer_get_end_iter(buf, &end);
        GtkTextMark* mark = gtk_text_buffer_get_insert(buf);
        gtk_text_buffer_place_cursor(buf, &end);
        if(gtk_widget_get_visible(log_scroll_)) {
          gtk_text_view_scroll_to_mark(
              GTK_TEXT_VIEW(log_text_view_),
              mark,
              0.0,
              FALSE,
              0.0,
              1.0);
        }
      });
    });

    session_->SetFilterOptions(filter_options_);
    if(settings_.mount_points) {
      session_->SetPreferredMountPoints(*settings_.mount_points);
    }
    session_->SetIndexSettings(settings_.index);

    UpdateStatusOperation("Idle");
    UpdateStatusSearchOptions();
    UpdateStatusObjects();
    UpdateStatusSelection();
    UpdateStatusSearchTime();
    UpdateStatusMemory();

    memory_timer_id_ = g_timeout_add(
        kMemoryUpdateIntervalMs,
        [](gpointer data) -> gboolean {
          static_cast<Impl*>(data)->UpdateStatusMemory();
          return G_SOURCE_CONTINUE;
        },
        this);

    gtk_widget_grab_focus(search_entry_);

    ApplyTrayAndHotkeySettings();

    Post([this] {
      if(!shut_down_ && session_) {
        session_->Start();
      }
    });
  }

  ~Impl() {
    Shutdown();
  }

  void Show() {
    gtk_window_present(GTK_WINDOW(window_));
  }

  void ShowAndActivate() {
    if(shut_down_ || !window_) {
      return;
    }
    gtk_widget_set_visible(window_, TRUE);
    gtk_window_present(GTK_WINDOW(window_));
    gtk_widget_grab_focus(search_entry_);
    gtk_editable_select_region(GTK_EDITABLE(search_entry_), 0, -1);
  }

  void ToggleVisible() {
    if(shut_down_ || !window_) {
      return;
    }
    if(gtk_widget_get_visible(window_) && gtk_window_is_active(GTK_WINDOW(window_))) {
      EnsureAppHold();
      gtk_widget_set_visible(window_, FALSE);
    }
    else {
      ShowAndActivate();
    }
  }

  gboolean OnCloseRequest() {
    if(!quitting_ && settings_.show_tray_icon && settings_.close_to_tray) {
      EnsureAppHold();
      gtk_widget_set_visible(window_, FALSE);
      return TRUE;
    }
    Shutdown();
    return FALSE;
  }

  void QuitApplication() {
    quitting_ = true;
    ReleaseAppHold();
    Shutdown();
    if(app_) {
      g_application_quit(G_APPLICATION(app_));
    }
  }

  void Shutdown() {
    if(shut_down_) {
      return;
    }
    shut_down_ = true;
    alive_->store(false, std::memory_order_release);

    global_hotkey_.Unregister();
    tray_icon_.Hide();
    ReleaseAppHold();

    if(memory_timer_id_ != 0) {
      g_source_remove(memory_timer_id_);
      memory_timer_id_ = 0;
    }
    if(poll_timer_id_ != 0) {
      g_source_remove(poll_timer_id_);
      poll_timer_id_ = 0;
    }
    poll_timer_callback_ = nullptr;

    if(window_) {
      fission::ui::AppSettings::WindowBounds b;
      b.width = gtk_widget_get_width(window_);
      b.height = gtk_widget_get_height(window_);
      b.maximized = gtk_window_is_maximized(GTK_WINDOW(window_)) != FALSE;
      if(b.width > 0 && b.height > 0) {
        settings_.window_bounds = b;
      }
    }
    if(record_list_) {
      settings_.columns = record_list_->GetColumnLayout();
    }
    settings_.Save();

    log_sink_.reset();
    if(record_list_) {
      record_list_->Shutdown();
    }
    if(session_) {
      session_->Shutdown();
      session_->SaveChanges();
      session_.reset();
    }
    db_operator_.reset();
  }

  // FissionSessionProvider integration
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
            p->fn();
          }
          return G_SOURCE_REMOVE;
        },
        payload,
        [](gpointer data) { delete static_cast<Payload*>(data); });
  }

  void UpdateStatusOperation(std::string_view op) {
    std::string const text = op.empty() ? "Idle" : std::string(op);
    gtk_label_set_text(GTK_LABEL(status_operation_), text.c_str());
  }

  void ShowErrorAlert(std::string_view message) {
    std::string const msg(message);
    GtkAlertDialog* dialog = gtk_alert_dialog_new("Fission");
    gtk_alert_dialog_set_detail(dialog, msg.c_str());
    gtk_alert_dialog_show(dialog, GTK_WINDOW(window_));
    g_object_unref(dialog);
  }

  void HandleViewUpdated() {
    if(!session_) {
      return;
    }
    bool const sort_changed = record_list_->ShowSortIndicatorFor(
        session_->GetSortColumn(),
        session_->IsSortAscending());
    record_list_->HandleDataViewUpdated(
        session_->GetDatabase(),
        session_->GetView(),
        session_->IsSortAscending(),
        sort_changed ? RecordListView::ScrollTo::Start
                     : RecordListView::ScrollTo::SameRecord);
    UpdateStatusObjects();
    UpdateStatusSelection();
    UpdateStatusSearchTime();
  }

  void HandleViewChanged(fsdb::ViewChanges const& changes) {
    record_list_->HandleViewChanged(changes);
    UpdateStatusObjects();
    UpdateStatusSelection();
  }

  void ScheduleTimer(std::chrono::milliseconds delay, std::function<void()> callback) {
    CancelTimer();
    poll_timer_callback_ = std::move(callback);
    guint const ms = static_cast<guint>(std::max<long long>(delay.count(), 1));
    poll_timer_id_ = g_timeout_add(
        ms,
        [](gpointer data) -> gboolean {
          auto* self = static_cast<Impl*>(data);
          self->poll_timer_id_ = 0;
          if(self->poll_timer_callback_) {
            auto cb = std::move(self->poll_timer_callback_);
            self->poll_timer_callback_ = nullptr;
            cb();
          }
          return G_SOURCE_REMOVE;
        },
        this);
  }

  void CancelTimer() {
    if(poll_timer_id_ != 0) {
      g_source_remove(poll_timer_id_);
      poll_timer_id_ = 0;
    }
    poll_timer_callback_ = nullptr;
  }

 private:
  void RegisterActions() {
    auto add_simple =
        [&](char const* name, GCallback cb, char const* const* accels = nullptr) {
          GSimpleAction* act = g_simple_action_new(name, nullptr);
          g_signal_connect(act, "activate", cb, this);
          g_action_map_add_action(G_ACTION_MAP(window_), G_ACTION(act));
          g_object_unref(act);
          if(accels) {
            std::string const detailed = std::string("win.") + name;
            gtk_application_set_accels_for_action(app_, detailed.c_str(), accels);
          }
        };

    auto add_toggle = [&](char const* name,
                          bool initial,
                          GCallback cb,
                          char const* const* accels = nullptr) {
      GSimpleAction* act = g_simple_action_new_stateful(
          name,
          nullptr,
          g_variant_new_boolean(initial));
      g_signal_connect(act, "change-state", cb, this);
      g_action_map_add_action(G_ACTION_MAP(window_), G_ACTION(act));
      g_object_unref(act);
      if(accels) {
        std::string const detailed = std::string("win.") + name;
        gtk_application_set_accels_for_action(app_, detailed.c_str(), accels);
      }
    };

    static char const* const kQuitAccels[] = {"<Primary>q", nullptr};
    static char const* const kPrefsAccels[] = {"<Primary>comma", nullptr};
    static char const* const kLogAccels[] = {"<Primary>l", nullptr};

    add_simple(
        "quit",
        G_CALLBACK(+[](GSimpleAction*, GVariant*, gpointer d) {
          static_cast<Impl*>(d)->QuitApplication();
        }),
        kQuitAccels);

    add_simple(
        "preferences",
        G_CALLBACK(+[](GSimpleAction*, GVariant*, gpointer d) {
          static_cast<Impl*>(d)->OnClickOptions();
        }),
        kPrefsAccels);

    add_simple("about", G_CALLBACK(+[](GSimpleAction*, GVariant*, gpointer d) {
                 static_cast<Impl*>(d)->ShowAboutDialog();
               }));

    add_simple(
        "open-log-folder",
        G_CALLBACK(+[](GSimpleAction*, GVariant*, gpointer d) {
          static_cast<Impl*>(d)->OpenLogDirectory(
              fission::ui::LogDirectory(),
              "Log folder");
        }));

    add_simple(
        "open-daemon-log-folder",
        G_CALLBACK(+[](GSimpleAction*, GVariant*, gpointer d) {
          static_cast<Impl*>(d)->OpenLogDirectory(
              fission::ui::DaemonLogDirectory(),
              "Daemon log folder");
        }));

    add_toggle(
        "toggle-log",
        true,
        G_CALLBACK(+[](GSimpleAction* act, GVariant* val, gpointer d) {
          g_simple_action_set_state(act, val);
          static_cast<Impl*>(d)->SetLogVisible(g_variant_get_boolean(val) != FALSE);
        }),
        kLogAccels);

    auto bind_filter = [&](char const* name,
                           bool initial,
                           bool DatabaseOperator::FilterOptions::* field) {
      struct FilterCtx {
        Impl* impl;
        bool DatabaseOperator::FilterOptions::* field;
      };
      auto* ctx = new FilterCtx{this, field};
      GSimpleAction* act = g_simple_action_new_stateful(
          name,
          nullptr,
          g_variant_new_boolean(initial));
      g_signal_connect_data(
          act,
          "change-state",
          G_CALLBACK(+[](GSimpleAction* a, GVariant* val, gpointer data) {
            g_simple_action_set_state(a, val);
            auto* c = static_cast<FilterCtx*>(data);
            c->impl->SetFilterField(c->field, g_variant_get_boolean(val) != FALSE);
          }),
          ctx,
          [](gpointer data, GClosure*) { delete static_cast<FilterCtx*>(data); },
          static_cast<GConnectFlags>(0));
      g_action_map_add_action(G_ACTION_MAP(window_), G_ACTION(act));
      g_object_unref(act);
    };

    bind_filter("search-files", true, &DatabaseOperator::FilterOptions::files);
    bind_filter("search-dirs", true, &DatabaseOperator::FilterOptions::directories);
    bind_filter("search-paths", true, &DatabaseOperator::FilterOptions::paths);
    bind_filter("search-case", false, &DatabaseOperator::FilterOptions::case_sensitive);
    bind_filter("search-regex", false, &DatabaseOperator::FilterOptions::regex);
  }

  GMenu* BuildMenuModel() {
    GMenu* bar = g_menu_new();

    GMenu* file_menu = g_menu_new();
    g_menu_append(file_menu, "_Quit", "win.quit");
    g_menu_append_submenu(bar, "_File", G_MENU_MODEL(file_menu));
    g_object_unref(file_menu);

    GMenu* edit_menu = g_menu_new();
    g_menu_append(edit_menu, "_Preferences\u2026", "win.preferences");
    g_menu_append_submenu(bar, "_Edit", G_MENU_MODEL(edit_menu));
    g_object_unref(edit_menu);

    GMenu* view_menu = g_menu_new();
    g_menu_append(view_menu, "Event Log", "win.toggle-log");
    g_menu_append_submenu(bar, "_View", G_MENU_MODEL(view_menu));
    g_object_unref(view_menu);

    GMenu* search_menu = g_menu_new();
    GMenu* search_sec1 = g_menu_new();
    g_menu_append(search_sec1, "Files", "win.search-files");
    g_menu_append(search_sec1, "Directories", "win.search-dirs");
    g_menu_append(search_sec1, "Paths", "win.search-paths");
    g_menu_append_section(search_menu, nullptr, G_MENU_MODEL(search_sec1));
    g_object_unref(search_sec1);

    GMenu* search_sec2 = g_menu_new();
    g_menu_append(search_sec2, "Case Sensitive", "win.search-case");
    g_menu_append(search_sec2, "Regular Expression", "win.search-regex");
    g_menu_append_section(search_menu, nullptr, G_MENU_MODEL(search_sec2));
    g_object_unref(search_sec2);

    g_menu_append_submenu(bar, "_Search", G_MENU_MODEL(search_menu));
    g_object_unref(search_menu);

    GMenu* help_menu = g_menu_new();
    GMenu* help_sec1 = g_menu_new();
    g_menu_append(help_sec1, "Open _Log Folder", "win.open-log-folder");
    g_menu_append(
        help_sec1,
        "Open _Daemon Log Folder",
        "win.open-daemon-log-folder");
    g_menu_append_section(help_menu, nullptr, G_MENU_MODEL(help_sec1));
    g_object_unref(help_sec1);
    GMenu* help_sec2 = g_menu_new();
    g_menu_append(help_sec2, "_About Fission", "win.about");
    g_menu_append_section(help_menu, nullptr, G_MENU_MODEL(help_sec2));
    g_object_unref(help_sec2);
    g_menu_append_submenu(bar, "_Help", G_MENU_MODEL(help_menu));
    g_object_unref(help_menu);

    return bar;
  }

  void BuildUI() {
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    GMenu* menu_model = BuildMenuModel();
    GtkWidget* menu_bar = gtk_popover_menu_bar_new_from_model(
        G_MENU_MODEL(menu_model));
    g_object_unref(menu_model);
    gtk_box_append(GTK_BOX(root), menu_bar);

    search_entry_ = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(
        GTK_SEARCH_ENTRY(search_entry_),
        "Search files and folders");
    gtk_widget_set_margin_top(search_entry_, 6);
    gtk_widget_set_margin_bottom(search_entry_, 6);
    gtk_widget_set_margin_start(search_entry_, 6);
    gtk_widget_set_margin_end(search_entry_, 6);
    g_signal_connect(
        search_entry_,
        "search-changed",
        G_CALLBACK(+[](GtkSearchEntry* entry, gpointer data) {
          auto* self = static_cast<Impl*>(data);
          if(self->session_) {
            char const* text = gtk_editable_get_text(GTK_EDITABLE(entry));
            self->session_->SetSearchTerm(text ? text : "");
          }
        }),
        this);
    gtk_box_append(GTK_BOX(root), search_entry_);

    paned_ = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_vexpand(paned_, TRUE);
    gtk_widget_set_margin_start(paned_, 6);
    gtk_widget_set_margin_end(paned_, 6);

    record_list_ = std::make_unique<RecordListView>();
    gtk_paned_set_start_child(
        GTK_PANED(paned_),
        GTK_WIDGET(record_list_->NativeWidget()));
    gtk_paned_set_resize_start_child(GTK_PANED(paned_), TRUE);
    gtk_paned_set_shrink_start_child(GTK_PANED(paned_), FALSE);

    log_scroll_ = gtk_scrolled_window_new();
    gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(log_scroll_), TRUE);
    gtk_widget_set_size_request(log_scroll_, -1, 100);

    log_text_view_ = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(log_text_view_), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(log_text_view_), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(log_text_view_), TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(log_scroll_), log_text_view_);

    gtk_paned_set_end_child(GTK_PANED(paned_), log_scroll_);
    gtk_paned_set_resize_end_child(GTK_PANED(paned_), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(paned_), TRUE);
    gtk_box_append(GTK_BOX(root), paned_);

    // Status bar
    gtk_box_append(GTK_BOX(root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    GtkWidget* status_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_top(status_bar, 3);
    gtk_widget_set_margin_bottom(status_bar, 3);
    gtk_widget_set_margin_start(status_bar, 8);
    gtk_widget_set_margin_end(status_bar, 8);

    status_operation_ = MakeStatusLabel(0.0f, 0);
    gtk_widget_set_hexpand(status_operation_, TRUE);
    status_selection_ = MakeStatusLabel(0.0f, 24);
    status_objects_ = MakeStatusLabel(0.0f, 22);
    status_search_time_ = MakeStatusLabel(1.0f, 8);
    status_options_ = MakeStatusLabel(0.5f, 11);
    status_memory_ = MakeStatusLabel(1.0f, 22);

    auto append_pane = [&](GtkWidget* w, bool sep_before) {
      if(sep_before) {
        gtk_box_append(
            GTK_BOX(status_bar),
            gtk_separator_new(GTK_ORIENTATION_VERTICAL));
      }
      gtk_box_append(GTK_BOX(status_bar), w);
    };
    append_pane(status_operation_, false);
    append_pane(status_selection_, true);
    append_pane(status_objects_, true);
    append_pane(status_search_time_, true);
    append_pane(status_options_, true);
    append_pane(status_memory_, true);

    gtk_box_append(GTK_BOX(root), status_bar);
    gtk_window_set_child(GTK_WINDOW(window_), root);
  }

  void SetLogVisible(bool visible) {
    gtk_widget_set_visible(log_scroll_, visible ? TRUE : FALSE);
    if(visible) {
      GtkTextBuffer* buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_text_view_));
      GtkTextIter end;
      gtk_text_buffer_get_end_iter(buf, &end);
      GtkTextMark* mark = gtk_text_buffer_get_insert(buf);
      gtk_text_buffer_place_cursor(buf, &end);
      gtk_text_view_scroll_to_mark(
          GTK_TEXT_VIEW(log_text_view_),
          mark,
          0.0,
          FALSE,
          0.0,
          1.0);
    }
  }

  void OpenLogDirectory(boost::filesystem::path const& dir, std::string_view label) {
    if(dir.empty()) {
      ShowErrorAlert("Could not determine " + std::string(label) + ".");
      return;
    }
    boost::system::error_code ec;
    if(!boost::filesystem::is_directory(dir, ec)) {
      ShowErrorAlert(std::string(label) + " does not exist:\n" + dir.string());
      return;
    }
    GFile* file = g_file_new_for_path(dir.c_str());
    GtkFileLauncher* launcher = gtk_file_launcher_new(file);
    gtk_file_launcher_launch(launcher, GTK_WINDOW(window_), nullptr, nullptr, nullptr);
    g_object_unref(launcher);
    g_object_unref(file);
  }

  void SetFilterField(bool DatabaseOperator::FilterOptions::* field, bool value) {
    filter_options_.*field = value;
    if(session_) {
      session_->SetFilterOptions(filter_options_);
    }
    UpdateStatusSearchOptions();
  }

  void OnClickOptions() {
    if(!session_) {
      return;
    }
    OptionsDialog options;
    options.SetVolumeInfo(
        session_->GetSystemVolumes(),
        session_->GetSelectedVolumes());
    {
      auto const db = session_->GetDatabase().reader();
      options.SetIndexSettings(
          session_->GetIndexSettings(),
          db->file_count(),
          db->directory_count());
    }
    options.SetSizeScale(settings_.size_scale);
    options.SetShowTrayIcon(settings_.show_tray_icon);
    options.SetCloseToTray(settings_.close_to_tray);
    options.SetToggleHotkey(settings_.toggle_hotkey);

    if(options.ShowModal(window_)) {
      session_->SetSelectedVolumes(options.GetCheckedVolumes());
      session_->SetIndexSettings(options.GetIndexSettings());
      if(options.RescanRequested()) {
        session_->Rescan();
      }

      if(options.ResetColumnsRequested()) {
        settings_.columns = fission::ui::RecordListLayout();
        record_list_->SetColumnLayout(settings_.columns);
      }
      settings_.size_scale = options.GetSizeScale();
      record_list_->SetSizeScale(settings_.size_scale);

      settings_.show_tray_icon = options.GetShowTrayIcon();
      settings_.close_to_tray = options.GetCloseToTray();
      settings_.toggle_hotkey = options.GetToggleHotkey();
      ApplyTrayAndHotkeySettings();

      settings_.mount_points = session_->GetSelectedMountPoints();
      settings_.index = session_->GetIndexSettings();
      settings_.Save();
    }
  }

  void ShowAboutDialog() {
    gtk_show_about_dialog(
        GTK_WINDOW(window_),
        "program-name",
        "Fission",
        "comments",
        "Finds files and folders by name, instantly.",
        "copyright",
        "Copyright (c) 2026 Christopher Glover",
        "license-type",
        GTK_LICENSE_APACHE_2_0,
        "logo-icon-name",
        "fission",
        nullptr);
  }

  void UpdateStatusSearchOptions() {
    auto const options = session_ ? session_->GetFilterOptions() : filter_options_;
    gtk_label_set_text(
        GTK_LABEL(status_options_),
        fission::ui::FormatSearchOptions(options).c_str());
  }

  void UpdateStatusObjects() {
    if(!session_) {
      return;
    }
    std::size_t filtered_count = 0;
    std::size_t total_count = 0;
    {
      auto const db = session_->GetDatabase().reader();
      total_count = db->file_count() + db->directory_count();
      filtered_count = session_->GetView().get(db).size();
    }
    gtk_label_set_text(
        GTK_LABEL(status_objects_),
        fission::ui::FormatObjectCount(filtered_count, total_count).c_str());
  }

  void UpdateStatusSelection() {
    gtk_label_set_text(
        GTK_LABEL(status_selection_),
        fission::ui::FormatSelectionStats(record_list_->GetSelectionStats()).c_str());
  }

  void UpdateStatusSearchTime() {
    gtk_label_set_text(
        GTK_LABEL(status_search_time_),
        fission::ui::FormatSearchDuration(
            session_ ? session_->GetLastSearchDuration() : std::nullopt)
            .c_str());
  }

  void UpdateStatusMemory() {
    auto const status = fission::ui::FormatMemoryStatus(get_process_memory_usage());
    gtk_label_set_text(GTK_LABEL(status_memory_), status.summary.c_str());
    gtk_widget_set_tooltip_text(
        status_memory_,
        status.tooltip.empty() ? nullptr : status.tooltip.c_str());
  }

  MainWindow* owner_ = nullptr;
  GtkApplication* app_ = nullptr;
  std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(
      true);

  GtkWidget* window_ = nullptr;
  GtkWidget* search_entry_ = nullptr;
  GtkWidget* paned_ = nullptr;
  GtkWidget* log_scroll_ = nullptr;
  GtkWidget* log_text_view_ = nullptr;

  GtkWidget* status_operation_ = nullptr;
  GtkWidget* status_selection_ = nullptr;
  GtkWidget* status_objects_ = nullptr;
  GtkWidget* status_search_time_ = nullptr;
  GtkWidget* status_options_ = nullptr;
  GtkWidget* status_memory_ = nullptr;

  guint memory_timer_id_ = 0;
  guint poll_timer_id_ = 0;
  std::function<void()> poll_timer_callback_;

  void EnsureAppHold() {
    if(!app_held_ && app_) {
      g_application_hold(G_APPLICATION(app_));
      app_held_ = true;
    }
  }

  void ReleaseAppHold() {
    if(app_held_ && app_) {
      g_application_release(G_APPLICATION(app_));
      app_held_ = false;
    }
  }

  void ApplyTrayAndHotkeySettings() {
    if(settings_.show_tray_icon) {
      std::string icon_name = "system-search";
      if(GdkDisplay* display = gdk_display_get_default()) {
        GtkIconTheme* theme = gtk_icon_theme_get_for_display(display);
        if(theme && gtk_icon_theme_has_icon(theme, "fission")) {
          icon_name = "fission";
        }
      }
      tray_icon_.Show(
          fission::ui::TrayIcon::Callbacks{
              .is_visible =
                  [this] {
                    return window_ && gtk_widget_get_visible(window_);
                  },
              .on_toggle = [this] { ToggleVisible(); },
              .on_preferences =
                  [this] {
                    ShowAndActivate();
                    OnClickOptions();
                  },
              .on_quit = [this] { QuitApplication(); },
          },
          std::move(icon_name));
    }
    else {
      tray_icon_.Hide();
    }

    if(!global_hotkey_.Register(settings_.toggle_hotkey, [this] {
         ToggleVisible();
       })) {
      LOG(WARNING) << "Could not register global hotkey: "
                   << settings_.toggle_hotkey.ToString();
    }
  }

  std::unique_ptr<RecordListView> record_list_;
  DatabaseOperator::FilterOptions filter_options_;
  fission::ui::AppSettings settings_;
  fission::ui::TrayIcon tray_icon_;
  fission::ui::GlobalHotkey global_hotkey_;
  std::unique_ptr<fission::ui::LogWindowSink> log_sink_;
  std::unique_ptr<DatabaseOperator> db_operator_;
  std::unique_ptr<FissionSession> session_;
  bool shut_down_ = false;
  bool quitting_ = false;
  bool app_held_ = false;
};

// ----------------------------------------------------------------------------
// FissionSessionProvider integration
// ----------------------------------------------------------------------------

// NOLINTNEXTLINE(performance-unnecessary-value-param)
void FissionSessionProvider::Post(std::function<void()> f) {
  static_cast<MainWindow*>(this)->impl_->Post(std::move(f));
}

void FissionSessionProvider::SetStatus(std::string_view status) {
  static_cast<MainWindow*>(this)->impl_->UpdateStatusOperation(status);
}

void FissionSessionProvider::ShowError(std::string_view message) {
  static_cast<MainWindow*>(this)->impl_->ShowErrorAlert(message);
}

void FissionSessionProvider::FatalError(std::string_view message) {
  ShowError(message);
  std::exit(1);
}

void FissionSessionProvider::ViewUpdated() {
  static_cast<MainWindow*>(this)->impl_->HandleViewUpdated();
}

void FissionSessionProvider::ViewChanged(fsdb::ViewChanges const& changes) {
  static_cast<MainWindow*>(this)->impl_->HandleViewChanged(changes);
}

void FissionSessionProvider::ScheduleTimer(
    std::chrono::milliseconds delay,
    std::function<void()> callback) {
  static_cast<MainWindow*>(this)->impl_->ScheduleTimer(delay, std::move(callback));
}

void FissionSessionProvider::CancelTimer() {
  static_cast<MainWindow*>(this)->impl_->CancelTimer();
}

// ----------------------------------------------------------------------------
// MainWindow public C++ API
// ----------------------------------------------------------------------------

MainWindow::MainWindow(void* gtk_application)
    : impl_(std::make_unique<Impl>(this, GTK_APPLICATION(gtk_application))) {
}

MainWindow::~MainWindow() = default;

void MainWindow::Show() {
  impl_->Show();
}

void MainWindow::ShowAndActivate() {
  impl_->ShowAndActivate();
}

void MainWindow::Shutdown() {
  impl_->Shutdown();
}
