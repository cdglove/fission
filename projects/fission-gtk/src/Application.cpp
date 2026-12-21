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
#include "Application.hpp"

#include <csignal>
#include <glib-unix.h>
#include <gtk/gtk.h>

#include <memory>
#include <string>
#include <string_view>

#include <boost/nowide/filesystem.hpp>

#include "MainWindow.hpp"
#include "absl/log/log.h"
#include "fission/ui/MemoryCategory.hpp"
#include "fission/ui/SessionLog.hpp"

class Application::Impl {
 public:
  int Run(int argc, char* argv[]) {
    fission::ui::MemoryCategoryScope const scope(fission::ui::MemoryCategory::Ui);

    for(int i = 1; i < argc; ++i) {
      std::string_view const arg(argv[i]);
      if(arg == "--verbose" || arg == "-v") {
        verbose_ = true;
      }
    }

    GtkApplication* app = gtk_application_new(
        "com.cdglove.fission",
        G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(
        app,
        "activate",
        G_CALLBACK(+[](GtkApplication* a, gpointer data) {
          static_cast<Impl*>(data)->OnActivate(a);
        }),
        this);
    g_signal_connect(
        app,
        "shutdown",
        G_CALLBACK(+[](GApplication* /*a*/, gpointer data) {
          static_cast<Impl*>(data)->OnShutdown();
        }),
        this);

    guint const sigterm_id = g_unix_signal_add(
        SIGTERM,
        [](gpointer data) -> gboolean {
          g_application_quit(G_APPLICATION(data));
          return G_SOURCE_REMOVE;
        },
        app);

    // Pass only argv[0] so GApplication doesn't reject --verbose.
    int const status = g_application_run(G_APPLICATION(app), 1, argv);
    if(g_main_context_find_source_by_id(nullptr, sigterm_id) != nullptr) {
      g_source_remove(sigterm_id);
    }
    g_object_unref(app);
    return status;
  }

 private:
  void OnActivate(GtkApplication* app) {
    if(main_window_) {
      main_window_->ShowAndActivate();
      return;
    }
    boost::nowide::nowide_filesystem();
    session_log_ = std::make_unique<fission::ui::SessionLog>(verbose_);

    main_window_ = std::make_unique<MainWindow>(app);
    main_window_->Show();

    if(!session_log_->error().empty()) {
      LOG(WARNING) << session_log_->error();
    }
  }

  void OnShutdown() {
    if(main_window_) {
      main_window_->Shutdown();
      main_window_.reset();
    }
    session_log_.reset();
  }

  bool verbose_ = false;
  std::unique_ptr<MainWindow> main_window_;
  std::unique_ptr<fission::ui::SessionLog> session_log_;
};

Application::Application()
    : impl_(std::make_unique<Impl>()) {
}

Application::~Application() = default;

int Application::Run(int argc, char* argv[]) {
  return impl_->Run(argc, argv);
}
