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
#include "ArrangeColumnsDialog.hpp"

#include <gtk/gtk.h>

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

#include "fission/ui/RecordListState.hpp"

namespace {

class ArrangeColumnsDialogImpl {
 public:
  ArrangeColumnsDialogImpl(GtkWindow* parent, fission::ui::RecordListLayout const& current)
      : columns_(current.columns()) {
    window_ = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window_), "Arrange Columns");
    gtk_window_set_modal(GTK_WINDOW(window_), TRUE);
    if(parent) {
      gtk_window_set_transient_for(GTK_WINDOW(window_), parent);
    }
    gtk_window_set_default_size(GTK_WINDOW(window_), 360, 280);

    BuildUI();
  }

  std::optional<fission::ui::RecordListLayout> RunModal() {
    loop_ = g_main_loop_new(nullptr, FALSE);
    gtk_window_present(GTK_WINDOW(window_));
    g_main_loop_run(loop_);
    g_main_loop_unref(loop_);
    loop_ = nullptr;
    gtk_window_destroy(GTK_WINDOW(window_));

    if(accepted_) {
      return fission::ui::RecordListLayout(columns_);
    }
    return std::nullopt;
  }

 private:
  void BuildUI() {
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    GtkWidget* prompt = gtk_label_new(
        "Choose the columns to show, and their order:");
    gtk_label_set_xalign(GTK_LABEL(prompt), 0.0f);
    gtk_box_append(GTK_BOX(root), prompt);

    GtkWidget* mid = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_vexpand(mid, TRUE);

    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_widget_set_hexpand(scroll, TRUE);
    gtk_widget_set_vexpand(scroll, TRUE);

    list_box_ = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list_box_), GTK_SELECTION_SINGLE);
    g_signal_connect(
        list_box_,
        "row-selected",
        G_CALLBACK(+[](GtkListBox* /*box*/, GtkListBoxRow* /*row*/, gpointer d) {
          static_cast<ArrangeColumnsDialogImpl*>(d)->UpdateMoveButtons();
        }),
        this);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list_box_);
    gtk_box_append(GTK_BOX(mid), scroll);

    GtkWidget* side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    move_up_ = gtk_button_new_with_label("Move Up");
    g_signal_connect(
        move_up_,
        "clicked",
        G_CALLBACK(+[](GtkButton* /*b*/, gpointer d) {
          static_cast<ArrangeColumnsDialogImpl*>(d)->MoveSelected(-1);
        }),
        this);
    move_down_ = gtk_button_new_with_label("Move Down");
    g_signal_connect(
        move_down_,
        "clicked",
        G_CALLBACK(+[](GtkButton* /*b*/, gpointer d) {
          static_cast<ArrangeColumnsDialogImpl*>(d)->MoveSelected(+1);
        }),
        this);
    gtk_box_append(GTK_BOX(side), move_up_);
    gtk_box_append(GTK_BOX(side), move_down_);
    gtk_box_append(GTK_BOX(mid), side);
    gtk_box_append(GTK_BOX(root), mid);

    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);

    GtkWidget* cancel_btn = gtk_button_new_with_label("Cancel");
    g_signal_connect(
        cancel_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton* /*b*/, gpointer d) {
          static_cast<ArrangeColumnsDialogImpl*>(d)->Finish(false);
        }),
        this);
    GtkWidget* ok_btn = gtk_button_new_with_label("OK");
    gtk_widget_add_css_class(ok_btn, "suggested-action");
    g_signal_connect(
        ok_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton* /*b*/, gpointer d) {
          static_cast<ArrangeColumnsDialogImpl*>(d)->Finish(true);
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
          static_cast<ArrangeColumnsDialogImpl*>(d)->Finish(false);
          return TRUE;
        }),
        this);

    GtkEventController* key = gtk_event_controller_key_new();
    g_signal_connect(
        key,
        "key-pressed",
        G_CALLBACK(
            +[](GtkEventControllerKey* /*c*/,
                guint keyval,
                guint /*keycode*/,
                GdkModifierType /*state*/,
                gpointer d) -> gboolean {
              if(keyval == GDK_KEY_Escape) {
                static_cast<ArrangeColumnsDialogImpl*>(d)->Finish(false);
                return TRUE;
              }
              return FALSE;
            }),
        this);
    gtk_widget_add_controller(window_, key);

    PopulateList(0);
  }

  void PopulateList(int select_row) {
    populating_ = true;
    while(GtkWidget* child = gtk_widget_get_first_child(list_box_)) {
      gtk_list_box_remove(GTK_LIST_BOX(list_box_), child);
    }

    for(std::size_t i = 0; i < columns_.size(); ++i) {
      GtkWidget* check = gtk_check_button_new_with_label(
          fission::ui::ColumnTitle(columns_[i].attribute));
      gtk_check_button_set_active(
          GTK_CHECK_BUTTON(check),
          columns_[i].visible ? TRUE : FALSE);
      gtk_widget_set_margin_top(check, 2);
      gtk_widget_set_margin_bottom(check, 2);
      gtk_widget_set_margin_start(check, 4);

      struct RowCb {
        ArrangeColumnsDialogImpl* self;
        std::size_t index;
      };
      auto* cb = new RowCb{this, i};
      g_signal_connect_data(
          check,
          "toggled",
          G_CALLBACK(+[](GtkCheckButton* btn, gpointer data) {
            auto* r = static_cast<RowCb*>(data);
            r->self->OnCheckboxToggled(btn, r->index);
          }),
          cb,
          [](gpointer data, GClosure*) { delete static_cast<RowCb*>(data); },
          static_cast<GConnectFlags>(0));

      gtk_list_box_append(GTK_LIST_BOX(list_box_), check);
    }

    if(select_row >= 0 && static_cast<std::size_t>(select_row) < columns_.size()) {
      GtkListBoxRow* row = gtk_list_box_get_row_at_index(
          GTK_LIST_BOX(list_box_),
          select_row);
      if(row) {
        gtk_list_box_select_row(GTK_LIST_BOX(list_box_), row);
      }
    }
    populating_ = false;
    UpdateMoveButtons();
  }

  void OnCheckboxToggled(GtkCheckButton* btn, std::size_t index) {
    if(populating_ || index >= columns_.size()) {
      return;
    }
    bool const checked = gtk_check_button_get_active(btn) != FALSE;
    if(!checked) {
      auto const visible_count = std::ranges::count_if(columns_, [](auto const& c) {
        return c.visible;
      });
      if(visible_count <= 1) {
        populating_ = true;
        gtk_check_button_set_active(btn, TRUE);
        populating_ = false;
        return;
      }
    }
    columns_[index].visible = checked;
  }

  void MoveSelected(int delta) {
    GtkListBoxRow* selected = gtk_list_box_get_selected_row(GTK_LIST_BOX(list_box_));
    if(!selected) {
      return;
    }
    int const row = gtk_list_box_row_get_index(selected);
    int const target = row + delta;
    if(row < 0 || target < 0 || static_cast<std::size_t>(row) >= columns_.size() ||
       static_cast<std::size_t>(target) >= columns_.size()) {
      return;
    }
    std::swap(
        columns_[static_cast<std::size_t>(row)],
        columns_[static_cast<std::size_t>(target)]);
    PopulateList(target);
  }

  void UpdateMoveButtons() {
    GtkListBoxRow* selected = gtk_list_box_get_selected_row(GTK_LIST_BOX(list_box_));
    int const row = selected ? gtk_list_box_row_get_index(selected) : -1;
    gtk_widget_set_sensitive(move_up_, row > 0 ? TRUE : FALSE);
    gtk_widget_set_sensitive(
        move_down_,
        (row >= 0 && static_cast<std::size_t>(row + 1) < columns_.size()) ? TRUE
                                                                          : FALSE);
  }

  void Finish(bool accepted) {
    accepted_ = accepted;
    if(loop_ && g_main_loop_is_running(loop_)) {
      g_main_loop_quit(loop_);
    }
  }

  std::vector<fission::ui::RecordListColumn> columns_;
  GtkWidget* window_ = nullptr;
  GtkWidget* list_box_ = nullptr;
  GtkWidget* move_up_ = nullptr;
  GtkWidget* move_down_ = nullptr;
  GMainLoop* loop_ = nullptr;
  bool populating_ = false;
  bool accepted_ = false;
};

} // namespace

std::optional<fission::ui::RecordListLayout> ShowArrangeColumnsDialog(
    void* parent_window,
    fission::ui::RecordListLayout const& current) {
  ArrangeColumnsDialogImpl dialog(GTK_WINDOW(parent_window), current);
  return dialog.RunModal();
}
