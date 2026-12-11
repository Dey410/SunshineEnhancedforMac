/**
 * @file src/system_tray.cpp
 * @brief Definitions for the system tray icon and notification system.
 */
// macros
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1

  // The native macOS app owns the menu bar icon; standalone fallback uses the tooltip title.
  #define TRAY_ICON ""
  #define TRAY_ICON_PLAYING ""
  #define TRAY_ICON_PAUSING ""
  #define TRAY_ICON_LOCKED ""
  #include "platform/macos/misc.h"
  #include "platform/macos/native_host.h"

  #include <dispatch/dispatch.h>

  #define TRAY_MSG_NO_APP_RUNNING "Reload Apps"

namespace {
  /**
   * @brief Tell the native macOS app about an event the menu bar shows. Does nothing elsewhere.
   * @details As the app's service Sunshine Enhanced runs without its own menu bar, so these events reach
   *          the app instead, whether or not this process shows a tray.
   * @param type What happened, such as `stream_started`.
   * @param name The app or device it concerns, or empty.
   */
  void forward_to_native_app([[maybe_unused]] const std::string_view type, [[maybe_unused]] const std::string_view name = {}) {
    platf::native_host::publish(type, name);
  }
}  // namespace

  // standard includes
  #include <atomic>
  #include <condition_variable>
  #include <csignal>
  #include <cstring>
  #include <cwchar>
  #include <functional>
  #include <mutex>
  #include <queue>
  #include <string>
  #include <string_view>
  #include <thread>
  #include <utility>

  // lib includes
  #include <boost/filesystem.hpp>
  #include <tray/src/tray.h>

  // local includes
  #include "config.h"
  #include "confighttp.h"
  #include "logging.h"
  #include "network.h"
  #include "platform/common.h"
  #include "platform/windows/service_constants.h"
  #include "process.h"
  #include "src/entry_handler.h"
  #include "system_tray_lifecycle.h"
  #include "update.h"

using namespace std::literals;

// system_tray namespace
namespace system_tray {
  static std::atomic<bool> tray_initialized = false;
  static std::atomic<bool> tray_thread_running = false;
  static std::atomic<bool> tray_thread_should_exit = false;
  static std::thread tray_thread;

  static int init_tray();

  static void tray_log_bridge(enum tray_log_level level, const char *message) {
    if (!message) {
      return;
    }
    switch (level) {
      case TRAY_LOG_DEBUG:
        BOOST_LOG(debug) << message;
        break;
      case TRAY_LOG_INFO:
        BOOST_LOG(info) << message;
        break;
      case TRAY_LOG_WARNING:
        BOOST_LOG(warning) << message;
        break;
      case TRAY_LOG_ERROR:
        BOOST_LOG(error) << message;
        break;
    }
  }

  void tray_open_ui_cb([[maybe_unused]] struct tray_menu *item) {
    BOOST_LOG(info) << "Opening UI from system tray"sv;
    launch_ui();
  }

  void
    tray_force_stop_cb(struct tray_menu *item) {
    BOOST_LOG(info) << "Force stop from system tray"sv;
    proc::proc.terminate(true);
  }

  void tray_restart_cb([[maybe_unused]] struct tray_menu *item) {
    BOOST_LOG(info) << "Restarting from system tray"sv;

    proc::proc.terminate();
    platf::restart();
  }

  void tray_quit_cb([[maybe_unused]] struct tray_menu *item) {
    BOOST_LOG(info) << "Quitting from system tray"sv;

    proc::proc.terminate();

    lifetime::exit_sunshine(0, true);
  }

  static void tray_open_at_login_cb(struct tray_menu *item);

  // Tray menu
  static struct tray tray = {
    .icon = TRAY_ICON,
    .tooltip = PROJECT_NAME,
    .menu =
      (struct tray_menu[]) {
        // todo - use boost/locale to translate menu strings
        {.text = "Open Sunshine Enhanced", .cb = tray_open_ui_cb},
        {.text = "-"},
        // { .text = "-" },
        // { .text = "Donate",
        //   .submenu =
        //   (struct tray_menu[]) {
        //   { .text = "GitHub Sponsors", .cb = tray_donate_github_cb },
        //   { .text = "MEE6", .cb = tray_donate_mee6_cb },
        //   { .text = "Patreon", .cb = tray_donate_patreon_cb },
        //   { .text = "PayPal", .cb = tray_donate_paypal_cb },
        //   { .text = nullptr } } },
        // { .text = "-" },
        {.text = TRAY_MSG_NO_APP_RUNNING, .cb = tray_force_stop_cb},
        {.text = "Check for Update", .cb = [](tray_menu *) {
           BOOST_LOG(info) << "Manual update check requested from tray"sv;
           update::trigger_check(true);
         }},
        {.text = "Open at Login", .checkbox = 1, .cb = tray_open_at_login_cb},

        {.text = "Restart", .cb = tray_restart_cb},
        {.text = "Quit", .cb = tray_quit_cb},
        {.text = nullptr}
      },
    .iconPathCount = 4,
    .allIconPaths = {TRAY_ICON, TRAY_ICON_LOCKED, TRAY_ICON_PLAYING, TRAY_ICON_PAUSING},
  };

  static void tray_open_at_login_cb(struct tray_menu *item) {
    bool enable = !item->checked;
    BOOST_LOG(info) << (enable ? "Enabling"sv : "Disabling"sv) << " open at login from system tray"sv;
    platf::set_opens_at_login(enable);
    // Show what actually happened: the user may still need to approve it in System Settings.
    item->checked = platf::opens_at_login();
    tray_update(&tray);
  }

  template<typename Fn>
  static void run_on_tray_thread(Fn &&fn) {
    if (!tray_initialized.load()) {
      return;
    }

    fn();
  }

  static int init_tray() {

    int attempt = 0;
    int tray_init_result = -1;
    while (tray_init_result < 0 && attempt < 30) {
      tray_init_result = tray_init(&tray);
      if (tray_init_result >= 0) {
        break;
      }
      BOOST_LOG(warning) << "Failed to create system tray (attempt "sv << attempt + 1 << ')';
      std::this_thread::sleep_for(2s);
      ++attempt;
    }

    if (tray_init_result < 0) {
      BOOST_LOG(warning) << "Failed to create system tray after retries"sv;
      return 1;
    }

    BOOST_LOG(info) << "System tray created"sv;
    tray_initialized = true;
    return 0;
  }

  int system_tray() {
    if (init_tray() != 0) {
      return 1;
    }

    while (tray_loop(1) == 0) {
      BOOST_LOG(debug) << "System tray loop"sv;
    }

    tray_exit();

    tray_initialized = false;
    return 0;
  }

  void run_tray() {
    // The user can also change this in System Settings while Sunshine Enhanced isn't running.
    for (auto *item = tray.menu; item->text != nullptr; ++item) {
      if (item->cb == tray_open_at_login_cb) {
        item->checked = platf::opens_at_login();
      }
    }

    // AppKit only runs the menu bar on the main thread, which is where main() calls this from.
    // main() then runs the AppKit event loop there once startup is done.
    // No retries: unlike Windows' shell, a status item that fails once won't recover.
    tray_set_log_callback(&tray_log_bridge);
    if (tray_init(&tray) < 0) {
      BOOST_LOG(warning) << "Failed to create the menu bar icon"sv;
      return;
    }
    BOOST_LOG(info) << "System tray created"sv;
    tray_initialized = true;
  }

  int end_tray() {
    tray_initialized = false;
    // No tray thread on macOS: this wakes the main thread's event loop, and is safe from any thread.
    tray_exit();
    return 0;
  }

  // Persistent storage for tooltip/notification strings to avoid dangling pointers
  static std::string s_tooltip;
  static std::string s_notification_text;
  static std::string s_last_playing_app;

  void update_tray_playing(std::string app_name) {
    forward_to_native_app("stream_started", app_name);
    run_on_tray_thread([app_name = std::move(app_name)]() mutable {
      if (!app_name.empty() && app_name == s_last_playing_app && tray.icon && std::strcmp(tray.icon, TRAY_ICON_PLAYING) == 0) {
        return;
      }

      tray.notification_title = nullptr;
      tray.notification_text = nullptr;
      tray.notification_cb = nullptr;
      tray.notification_icon = nullptr;
      tray.icon = TRAY_ICON_PLAYING;

      char msg[256];
      static char force_close_msg[256];
      snprintf(msg, std::size(msg), "%s launched.", app_name.c_str());
      snprintf(force_close_msg, std::size(force_close_msg), "Force close [%s]", app_name.c_str());
      s_notification_text = msg;
      s_tooltip = "Streaming started for " + app_name;
      tray.notification_title = "App launched";
      tray.notification_text = s_notification_text.c_str();
      tray.notification_icon = TRAY_ICON_PLAYING;
      tray.tooltip = s_tooltip.c_str();
      tray.menu[2].text = force_close_msg;
      s_last_playing_app = std::move(app_name);
      tray_update(&tray);
    });
  }

  void update_tray_pausing(std::string app_name) {
    forward_to_native_app("stream_paused", app_name);
    run_on_tray_thread([app_name = std::move(app_name)]() {
      tray.notification_cb = nullptr;
      tray.notification_icon = nullptr;
      tray.notification_text = nullptr;
      tray.notification_title = nullptr;
      tray.icon = TRAY_ICON_PAUSING;

      char msg[256];
      snprintf(msg, std::size(msg), "Streaming paused for %s", app_name.c_str());
      s_notification_text = msg;
      tray.notification_title = "Stream Paused";
      tray.notification_text = s_notification_text.c_str();
      tray.notification_icon = TRAY_ICON_PAUSING;
      tray.tooltip = s_notification_text.c_str();
      tray_update(&tray);
    });
  }

  void update_tray_stopped(std::string app_name) {
    forward_to_native_app("stream_stopped", app_name);
    run_on_tray_thread([app_name = std::move(app_name)]() {
      tray.notification_cb = nullptr;
      tray.notification_icon = nullptr;
      tray.notification_text = nullptr;
      tray.notification_title = nullptr;
      tray.icon = TRAY_ICON;

      char msg[256];
      snprintf(msg, std::size(msg), "Streaming stopped for %s", app_name.c_str());
      s_notification_text = msg;
      tray.notification_icon = TRAY_ICON;
      tray.notification_title = "Application Stopped";
      tray.notification_text = s_notification_text.c_str();
      tray.tooltip = PROJECT_NAME;
      tray.menu[2].text = TRAY_MSG_NO_APP_RUNNING;
      s_last_playing_app.clear();
      tray_update(&tray);
    });
  }

  void
    update_tray_launch_error(std::string app_name, int exit_code) {
    forward_to_native_app(
      "launch_error",
      app_name.empty() ? ("exit " + std::to_string(exit_code)) : (app_name + " (exit " + std::to_string(exit_code) + ")")
    );
    run_on_tray_thread([app_name = std::move(app_name), exit_code]() {
      tray.notification_title = nullptr;
      tray.notification_text = nullptr;
      tray.notification_cb = nullptr;
      tray.notification_icon = nullptr;
      tray.icon = TRAY_ICON;

      char msg[256];
      snprintf(msg, std::size(msg), "Application %s exited too fast with code %d. Click here to terminate the stream.", app_name.c_str(), exit_code);
      s_notification_text = msg;
      tray.notification_icon = TRAY_ICON;
      tray.notification_title = "Launch Error";
      tray.notification_text = s_notification_text.c_str();
      tray.notification_cb = []() {
        BOOST_LOG(info) << "Force stop from notification"sv;
        proc::proc.terminate();
      };
      tray.tooltip = PROJECT_NAME;
      s_last_playing_app.clear();
      tray_update(&tray);
    });
  }

  void update_tray_require_pin() {
    forward_to_native_app("pin_required");
    run_on_tray_thread([]() {
      tray.notification_title = nullptr;
      tray.notification_text = nullptr;
      tray.notification_cb = nullptr;
      tray.notification_icon = nullptr;
      tray.icon = TRAY_ICON;

      tray.notification_title = "Incoming Pairing Request";
      tray.notification_text = "Click here to complete the pairing process";
      tray.notification_icon = TRAY_ICON_LOCKED;
      tray.tooltip = PROJECT_NAME;
      tray.notification_cb = []() {
        launch_ui("/clients");
      };
      tray_update(&tray);
    });
  }

  void
    update_tray_paired(std::string device_name) {
    forward_to_native_app("paired", device_name);
    run_on_tray_thread([device_name = std::move(device_name)]() {
      tray.notification_title = nullptr;
      tray.notification_text = nullptr;
      tray.notification_cb = nullptr;
      tray.notification_icon = nullptr;

      char msg[256];
      snprintf(msg, std::size(msg), "Device %s paired Succesfully. Please make sure you have access to the device.", device_name.c_str());
      tray.notification_title = "Device Paired Succesfully";
      static std::string s_paired_text;
      s_paired_text = msg;
      tray.notification_text = s_paired_text.c_str();
      tray.notification_icon = TRAY_ICON;
      tray.tooltip = PROJECT_NAME;
      tray_update(&tray);
    });
  }

  void
    update_tray_client_connected(std::string client_name) {
    forward_to_native_app("client_connected", client_name);
    run_on_tray_thread([client_name = std::move(client_name)]() {
      tray.notification_title = nullptr;
      tray.notification_text = nullptr;
      tray.notification_cb = nullptr;
      tray.notification_icon = nullptr;
      tray.icon = TRAY_ICON;

      char msg[256];
      snprintf(msg, std::size(msg), "%s has connected to the session.", client_name.c_str());
      tray.notification_title = "Client Connected";
      static std::string s_client_text;
      s_client_text = msg;
      tray.notification_text = s_client_text.c_str();
      tray.notification_icon = TRAY_ICON;
      tray.tooltip = PROJECT_NAME;
      tray_update(&tray);
    });
  }

  void update_tray_vigem_missing() {
    run_on_tray_thread([]() {
      tray.notification_title = nullptr;
      tray.notification_text = nullptr;
      tray.notification_cb = nullptr;
      tray.notification_icon = nullptr;
      tray.icon = TRAY_ICON;

      tray.notification_title = "Gamepad Input Unavailable";
      tray.notification_text = "ViGEm is not installed. Click for setup info";
      tray.notification_icon = TRAY_ICON;
      tray.tooltip = PROJECT_NAME;
      tray.notification_cb = []() {
        launch_ui("/");
      };
      tray_update(&tray);
    });
  }

  // Threading functions available on all platforms
  static void tray_thread_worker() {
    BOOST_LOG(info) << "System tray thread started"sv;

    // Initialize the tray in this thread
    if (init_tray() != 0) {
      BOOST_LOG(error) << "Failed to initialize tray in thread"sv;
      tray_thread_running = false;
      return;
    }

    tray_thread_running = true;

    // Run the event loop
    while (!tray_thread_should_exit) {
      tray_loop(1);
    }

    // Cleanup
    tray_exit();
    tray_initialized = false;
    tray_thread_running = false;
    BOOST_LOG(info) << "System tray thread ended"sv;
  }

  int init_tray_threaded() {
    if (tray_thread_running) {
      BOOST_LOG(warning) << "Tray thread is already running"sv;
      return 1;
    }

    static const std::string title_str = "Open Apollo (" + config::nvhttp.sunshine_name + ":" + std::to_string(net::map_port(confighttp::PORT_HTTPS)) + ")";
    tray.menu[0].text = title_str.c_str();

    if (config::sunshine.hide_tray_controls) {
      tray.menu[1].text = nullptr;
    }

    tray_thread_should_exit = false;

    try {
      tray_thread = std::thread(tray_thread_worker);

      // Wait for the thread to start and initialize
      const auto start_time = std::chrono::steady_clock::now();
      while (!tray_thread_running && !tray_thread_should_exit) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));

        // Timeout after 10 seconds
        if (std::chrono::steady_clock::now() - start_time > std::chrono::seconds(10)) {
          BOOST_LOG(error) << "Tray thread initialization timeout"sv;
          tray_thread_should_exit = true;
          if (tray_thread.joinable()) {
            tray_thread.join();
          }
          return 1;
        }
      }

      if (!tray_thread_running) {
        BOOST_LOG(error) << "Tray thread failed to start"sv;
        if (tray_thread.joinable()) {
          tray_thread.join();
        }
        return 1;
      }

      BOOST_LOG(info) << "System tray thread initialized successfully"sv;
      return 0;
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "Failed to create tray thread: " << e.what();
      return 1;
    }
  }

  int end_tray_threaded() {
    if (!tray_thread_running) {
      return 0;
    }

    BOOST_LOG(info) << "Stopping system tray thread"sv;
    tray_thread_should_exit = true;

    if (tray_thread.joinable()) {
      tray_thread.join();
    }

    return 0;
  }

  void tray_notify(const char *title, const char *text, void (*cb)()) {
    std::string title_copy = title ? std::string {title} : std::string {};
    std::string text_copy = text ? std::string {text} : std::string {};

    run_on_tray_thread([title_copy = std::move(title_copy), text_copy = std::move(text_copy), cb]() {
      tray.notification_title = nullptr;
      tray.notification_text = nullptr;
      tray.notification_cb = nullptr;
      tray.notification_icon = nullptr;
      tray.icon = TRAY_ICON;
      tray_update(&tray);

      static std::string s_notify_title;
      s_notify_title = title_copy;
      s_notification_text = text_copy;

      tray.icon = TRAY_ICON;
      tray.notification_title = s_notify_title.empty() ? nullptr : s_notify_title.c_str();
      tray.notification_text = s_notification_text.c_str();
      tray.notification_icon = TRAY_ICON;
      tray.tooltip = PROJECT_NAME;
      tray.notification_cb = cb;
      tray_update(&tray);
    });
  }

}  // namespace system_tray

#endif
