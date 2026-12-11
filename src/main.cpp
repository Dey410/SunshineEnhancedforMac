/**
 * @file src/main.cpp
 * @brief Definitions for the main entry point for Sunshine.
 */
// standard includes
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <codecvt>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <system_error>
#include <thread>

// local includes
#include "confighttp.h"
#include "entry_handler.h"
#include "file_handler.h"
#include "globals.h"
#include "host_stats.h"
#include "httpcommon.h"
#include "jthread.h"
#include "logging.h"
#include "main.h"
#include "network.h"
#include "nvhttp.h"
#include "pairing_recovery.h"
#include "process.h"
#include "pyrowave_host.h"
#include "rtsp.h"
#include "stream.h"
#include "shutdown_signal.h"
#include "system_tray.h"
#include "update.h"
#include "upnp.h"
#include "version_compare.h"
#include "uuid.h"
#include "video.h"
#include "session_history.h"
#include "state_storage.h"
#include "shutdown_phase.h"
#include "steam_auto_sync.h"
#include "webrtc_stream.h"

#include "platform/macos/display_policy.h"
#include "platform/macos/misc.h"
#include "platform/macos/native_host.h"
#include "platform/macos/virtual_display.h"

#include <mach-o/dyld.h>
#include <signal.h>
#include <unistd.h>

#define PROBE_DISPLAY_UUID "38F72B96-B00C-4F21-8B6C-E1BFF1602B0E"

extern "C" {
#include "rswrapper.h"
}

using namespace std::literals;

std::map<int, std::function<void()>> signal_handlers;

void on_signal_forwarder(int sig) {
  signal_handlers.at(sig)();
}

template<class FN>
void on_signal(int sig, FN &&fn) {
  signal_handlers.emplace(sig, std::forward<FN>(fn));

  std::signal(sig, on_signal_forwarder);
}

namespace {
  class shutdown_deadline_t {
  public:
    explicit shutdown_deadline_t(std::atomic_bool *signal_requested, bool supervised_machine_host, shutdown_phase::tracker_t &shutdown_phase):
        signal_requested_ {signal_requested},
        supervised_machine_host_ {supervised_machine_host},
        shutdown_phase_ {shutdown_phase} {
      // The machine host runs under systemd with SendSIGKILL=no so that the
      // display topology survives a stop. That makes this watchdog the only
      // thing that can end a shutdown whose joins never return: without it a
      // hung host outlives its unit, keeps the ports, and blocks every
      // upgrade and restart until someone kills it by hand. The preserve
      // request was already made when the signal arrived, so a forced exit
      // after the deadline loses nothing that a graceful exit would keep.
      try {
        worker_ = util::jthread([this](util::stop_token) {
          run();
        });
      } catch (const std::system_error &e) {
        BOOST_LOG(error) << "Unable to create the shutdown deadline watchdog: " << e.what();
      }
    }

    shutdown_deadline_t(const shutdown_deadline_t &) = delete;
    shutdown_deadline_t &operator=(const shutdown_deadline_t &) = delete;

    ~shutdown_deadline_t() {
      complete();
    }

    void arm() {
      if (!worker_.joinable()) {
        return;
      }
      std::lock_guard lock {mutex_};
      if (state_ == state_e::idle) {
        state_ = state_e::armed;
        cv_.notify_one();
      }
    }

    void complete() {
      {
        std::lock_guard lock {mutex_};
        if (state_ != state_e::firing) {
          state_ = state_e::completed;
        }
        cv_.notify_one();
      }

      // This object is owned by main(), never by its worker. Joining here
      // prevents a deadline thread from escaping into CRT/static teardown.
      if (worker_.joinable()) {
        worker_.join();
      }
    }

  private:
    enum class state_e {
      idle,
      armed,
      completed,
      firing,
    };

    void run() {
      std::unique_lock lock {mutex_};
      while (state_ == state_e::idle && (!signal_requested_ || !signal_requested_->load(std::memory_order_relaxed))) {
        // The Linux signal-wait thread may publish shutdown before main reaches
        // shutdown_event->view(). Poll the flag so that early startup remains
        // covered without doing lock-taking work in asynchronous signal context.
        cv_.wait_for(lock, std::chrono::milliseconds(50));
      }
      if (state_ == state_e::idle) {
        state_ = state_e::armed;
      }
      if (state_ != state_e::armed) {
        return;
      }

      // The machine host's unit allows 20 seconds for a stop; leave a margin so
      // the forced exit lands before systemd gives up on the unit.
      const auto deadline = supervised_machine_host_ ? std::chrono::seconds(15) : std::chrono::seconds(10);
      if (cv_.wait_until(lock, std::chrono::steady_clock::now() + deadline, [this] {
            return state_ != state_e::armed;
          })) {
        return;
      }

      // Completion and expiry serialize through mutex_. A recovered shutdown
      // therefore cannot leave a stale timer behind to trap later.
      state_ = state_e::firing;
      lock.unlock();
      if (supervised_machine_host_) {
        // The deadline must be unconditional: even an asynchronous log sink
        // can be blocked by the shutdown path that this watchdog protects.
        std::_Exit(lifetime::desired_exit_code);
      }
      BOOST_LOG(fatal) << deadline.count() << " seconds passed, yet Sunshine Enhanced's still running: Forcing shutdown; active shutdown phase: "sv
                       << shutdown_phase_.current_name();
      lifetime::debug_trap();
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    state_e state_ {state_e::idle};
    std::atomic_bool *signal_requested_ = nullptr;
    bool supervised_machine_host_ = false;
    shutdown_phase::tracker_t &shutdown_phase_;
    util::jthread worker_;
  };
}  // namespace

std::map<std::string_view, std::function<int(const char *name, int argc, char **argv)>> cmd_to_func {
  {"creds"sv, [](const char *name, int argc, char **argv) {
     return args::creds(name, argc, argv);
   }},
  {"help"sv, [](const char *name, int argc, char **argv) {
     return args::help(name);
   }},
  {"version"sv, [](const char *name, int argc, char **argv) {
     return args::version();
   }},
};

int main(int argc, char *argv[]) {
  // Helper that turns physical displays back on if the main process dies mid-stream.
  if (argc > 1 && argv[1] == platf::macos_virtual_display::restore_watchdog_arg) {
    return platf::macos_virtual_display::run_restore_watchdog(argc, argv);
  }

  // Started by the native app: take its socket out of the arguments before the config parser,
  // which reads anything starting with "--" as a command, and wait for the app's token.
  for (int index = 1; index < argc; ++index) {
    const auto native_host_fd = platf::native_host::parse_fd_flag(argv[index]);
    if (!native_host_fd) {
      continue;
    }
    std::copy(argv + index + 1, argv + argc + 1, argv + index);  // moves the terminating nullptr too
    --argc;
    if (!platf::native_host::start(*native_host_fd, [] {
          // The app is gone: shut down the way a quit from the app would.
          kill(getpid(), SIGTERM);
        })) {
      std::fputs("Sunshine Enhanced: the native app didn't send a valid token\n", stderr);
      return 1;
    }
    break;
  }
  auto native_host_guard = util::fail_guard([]() {
    platf::native_host::stop();
  });
  constexpr bool supervised_machine_host = false;

  lifetime::argv = argv;

  // Staged packages must report their version before assets or a user profile
  // exist. Keep this query independent of configuration and host startup.
  if (argc == 2 && argv[1] == "--version"sv) {
    std::printf("%s version: %s commit: %s\n", PROJECT_NAME, PROJECT_VERSION, PROJECT_VERSION_COMMIT);
    return 0;
  }

  // Explicit snapshot copies only: recover without parsing the host profile,
  // repairing its ACLs, initializing logging or changing driver preferences.
  if (const auto result = pairing_recovery::dispatch_native(argc, argv, std::cout, std::cerr)) {
    return *result;
  }

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
  // Use UTF-8 conversion for the default C++ locale (used by boost::log)
  std::locale utf8_locale(std::locale(), new std::codecvt_utf8<wchar_t>);
  std::locale::global(utf8_locale);
  boost::filesystem::path::imbue(utf8_locale);
#pragma GCC diagnostic pop

  mail::man = std::make_shared<safe::mail_raw_t>();

  // Bundle assets are referenced relative to the executable
  // (e.g. ../Resources/assets), so anchor cwd to Contents/MacOS.
  {
    char executable[2048];
    uint32_t size = sizeof(executable);
    if (_NSGetExecutablePath(executable, &size) == 0) {
      std::error_code ec;
      auto exec_dir = std::filesystem::weakly_canonical(std::filesystem::path {executable}, ec).parent_path();
      if (!ec) {
        std::filesystem::current_path(exec_dir, ec);
      }
      if (ec) {
        std::cerr << "Failed to set working directory to executable path: " << ec.message() << '\n';
      }
    }
  }

  // parse config file
  if (config::parse(argc, argv)) {
    return 0;
  }
  // The native app shows the menu bar and notifications; a second menu bar icon would only confuse.
  if (platf::native_host::active()) {
    config::sunshine.system_tray = false;
  }

  auto log_deinit_guard = logging::init(config::sunshine.min_log_level, config::sunshine.log_file);
  if (!log_deinit_guard) {
    BOOST_LOG(error) << "Logging failed to initialize"sv;
  }

#ifndef SUNSHINE_EXTERNAL_PROCESS
  // Setup third-party library logging
  logging::setup_av_logging(config::sunshine.min_log_level);
  logging::setup_libdisplaydevice_logging(config::sunshine.min_log_level);
#endif

  // logging can begin at this point
  // if anything is logged prior to this point, it will appear in stdout, but not in the log viewer in the UI
  // the version should be printed to the log before anything else
  BOOST_LOG(info) << PROJECT_NAME << " version: " << PROJECT_VERSION << " commit: " << PROJECT_VERSION_COMMIT;
  if (version_compare::is_prerelease_build(PROJECT_BUILD_CHANNEL, PROJECT_VERSION)) {
    BOOST_LOG(info) << "Prerelease build detected; default min_log_level is debug unless overridden.";
  }
  BOOST_LOG(info) << "Effective min_log_level=" << config::sunshine.min_log_level;

  // Log publisher metadata
  log_publisher_data();

  // Log modified_config_settings
  config::log_config_settings(config::modified_config_settings, false);
  config::modified_config_settings.clear();

  if (!config::sunshine.cmd.name.empty()) {
    auto fn = cmd_to_func.find(config::sunshine.cmd.name);
    if (fn == std::end(cmd_to_func)) {
      BOOST_LOG(fatal) << "Unknown command: "sv << config::sunshine.cmd.name;

      BOOST_LOG(info) << "Possible commands:"sv;
      for (auto &[key, _] : cmd_to_func) {
        BOOST_LOG(info) << '\t' << key;
      }

      return 7;
    }

    return fn->second(argv[0], config::sunshine.cmd.argc, config::sunshine.cmd.argv);
  }

  // With Open at Login on, only launchd's copy runs, so launchd can restart it if it crashes.
  // Handing over to or from it starts the new copy before the old one has quit. The native app
  // does that itself, and only for its own copies, so its service never hands over.
  if (!platf::native_host::active() && platf::defer_to_login_agent()) {
    return 0;
  }
  if (!platf::acquire_instance_lock(std::chrono::seconds {30})) {
    BOOST_LOG(fatal) << "Another copy of "sv << PROJECT_NAME << " is already running"sv;
    return 1;
  }

  // Display configuration is managed by the external Windows helper; no in-process init.

  // Construct the process-owned shutdown deadline before the session monitor.
  // Its cleanup guard also runs on early startup returns, so it must be able
  // to bound that join as well as the ordinary shutdown path below.
  auto shutdown_event = mail::man->event<bool>(mail::shutdown);
  auto &shutdown_signal_requested = lifetime::shutdown_signal_requested;
  shutdown_phase::tracker_t shutdown_phase_state;
  shutdown_deadline_t shutdown_deadline {&shutdown_signal_requested, supervised_machine_host, shutdown_phase_state};
  // Later guards drain stream/probe users first, including on startup returns.
  // Final Vulkan instance release must run before the owned deadline completes:
  // a vendor wait during static teardown would otherwise escape supervision.
  auto pyrowave_shutdown_guard = util::fail_guard([&shutdown_deadline, &shutdown_phase_state]() {
    shutdown_deadline.arm();
    shutdown_phase_state.set(shutdown_phase::phase_e::pyrowave_host_shutdown);
    pyrowave::host::shutdown();
  });

  task_pool.start(1);

#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  // Keep tray shutdown inside main's lifetime, including early startup returns.
  if (config::sunshine.system_tray) {
    system_tray::run_tray();
  }
  // Schedule periodic update checks if configured
  if (config::sunshine.update_check_interval_seconds > 0) {
    // Trigger an immediate update check on startup so users don't wait
    // a full interval before the first detection occurs.
    update::trigger_check(true);

    auto schedule_periodic = std::make_shared<std::function<void()>>();
    *schedule_periodic = [schedule_periodic]() {
      update::periodic();
      if (config::sunshine.update_check_interval_seconds > 0) {
        task_pool.pushDelayed(*schedule_periodic, std::chrono::seconds(config::sunshine.update_check_interval_seconds));
      }
    };
    task_pool.pushDelayed(*schedule_periodic, std::chrono::seconds(config::sunshine.update_check_interval_seconds));
  }
#endif

  // Other platforms retain their native signal/control handlers. Linux has
  // blocked these signals process-wide and consumes them synchronously above.
  on_signal(SIGINT, [&shutdown_signal_requested = shutdown_signal_requested, shutdown_event]() {
    shutdown_signal_requested.store(true, std::memory_order_relaxed);
    BOOST_LOG(info) << "Interrupt handler called"sv;

    // Undo waits also observe the signal flag above. Keep eager cleanup before
    // waking main so its teardown cannot overlap this callback's termination.
    proc::proc.terminate();
    // Break out of the main loop
    shutdown_event->raise(true);
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
    if (config::sunshine.system_tray) {
      system_tray::end_tray();
    }
#endif
  });

  on_signal(SIGTERM, [&shutdown_signal_requested = shutdown_signal_requested, shutdown_event]() {
    shutdown_signal_requested.store(true, std::memory_order_relaxed);
    BOOST_LOG(info) << "Terminate handler called"sv;

    // Break out of the main loop
    shutdown_event->raise(true);
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
    if (config::sunshine.system_tray) {
      system_tray::end_tray();
    }
#endif
  });

  proc::refresh(config::stream.file_apps);

  // If any of the following fail, we log an error and continue event though sunshine will not function correctly.
  // This allows access to the UI to fix configuration problems or view the logs.

  auto platf_deinit_guard = platf::init();
  if (!platf_deinit_guard) {
    BOOST_LOG(error) << "Platform failed to initialize"sv;
  }

  // Startup returns (e.g. a shutdown request during the encoder probe) skip the
  // ordered teardown at the end of main. proc::refresh above has already started
  // the virtual display lease thread, which lives in static storage; if it is
  // still joinable when CRT on-exit handlers run, std::thread's destructor
  // terminates the process. Run the same teardown here. The normal path performs
  // these steps itself and disables this guard once they are done.
  auto runtime_teardown_guard = util::fail_guard([&shutdown_deadline, &shutdown_phase_state]() {
    shutdown_deadline.arm();
    shutdown_phase_state.set(shutdown_phase::phase_e::task_pool_stop);
    task_pool.stop();
    shutdown_phase_state.set(shutdown_phase::phase_e::task_pool_join);
    task_pool.join();
  });

  // Steam's catalog can change while the server is running. The watcher is
  // started after logging/platform initialization and owns its shutdown
  // thread independently of the task pool.
  platf::steam::autosync::start();
  auto steam_autosync_guard = util::fail_guard([]() {
    platf::steam::autosync::stop();
  });

  auto host_stats_deinit_guard = host_stats::start();

  if (shutdown_event->peek()) {
    return lifetime::desired_exit_code;
  }

  auto proc_deinit_guard = proc::init();
  if (!proc_deinit_guard) {
    BOOST_LOG(error) << "Proc failed to initialize"sv;
  }

  if (shutdown_event->peek()) {
    return lifetime::desired_exit_code;
  }

  reed_solomon_init();
  auto input_deinit_guard = input::init();

  if (input::probe_gamepads()) {
    BOOST_LOG(warning) << "No gamepad input is available"sv;
  }

  auto startup_probe = [
  ]() {
    if (video::has_successful_encoder_probe()) {
      return;
    }
    if (video::probe_encoders()) {
      BOOST_LOG(error) << "Failed to probe encoders during startup.";
    }
  };

  // Initialize session history in its own directory so database hardening never
  // touches the shared config root that also contains credentials/pairing state.
  {
    std::filesystem::path state_path {config::nvhttp.file_state};
    const auto config_dir = state_path.parent_path();
    const auto history_dir = config_dir / "session_history";
    const auto history_db = history_dir / "session_history.db";

    // Best-effort alpha.1/alpha.2 migration: preserve any database that was
    // created in the shared config root before the storage was isolated.
    const auto legacy_history_db = config_dir / "session_history.db";
    auto move_if_needed = [](const std::filesystem::path &from, const std::filesystem::path &to) -> bool {
      std::error_code ec;
      const bool from_exists = std::filesystem::exists(from, ec);
      if (!from_exists || ec) {
        return false;
      }
      ec.clear();
      const bool to_exists = std::filesystem::exists(to, ec);
      if (to_exists || ec) {
        return false;
      }

      ec.clear();
      std::filesystem::create_directories(to.parent_path(), ec);
      if (ec) {
        BOOST_LOG(warning) << "session_history: failed to create isolated history directory "
                           << to.parent_path().string() << ": " << ec.message();
        return false;
      }

      std::filesystem::rename(from, to, ec);
      if (ec) {
        BOOST_LOG(warning) << "session_history: failed to move legacy database file "
                           << from.string() << " to " << to.string() << ": " << ec.message();
        return false;
      }

      return true;
    };
    const bool migrated_main_db = move_if_needed(legacy_history_db, history_db);
    if (migrated_main_db) {
      move_if_needed(legacy_history_db.string() + "-wal", history_db.string() + "-wal");
      move_if_needed(legacy_history_db.string() + "-shm", history_db.string() + "-shm");
    }

    session_history::init(history_db.string());
  }
  auto session_history_shutdown_guard = util::fail_guard([]() {
    session_history::shutdown();
  });

  if (http::init()) {
    BOOST_LOG(fatal) << "HTTP interface failed to initialize"sv;

    return -1;
  }

  std::thread configThread {confighttp::start};
  // The app retries until the API answers, so it can learn the address before the server listens.
  platf::native_host::send_ready(net::map_port(confighttp::PORT_HTTPS), file_handler::read_file(config::nvhttp.cert.c_str()));

  // Produce the capability cache before discovery can advertise the service
  // or GameStream discovery/launch can observe it. The config UI remains
  // available while the bounded synthetic probe runs.
  startup_probe();
  if (shutdown_event->peek()) {
    configThread.join();
    return lifetime::desired_exit_code;
  }

  std::unique_ptr<platf::deinit_t> mDNS;
  auto sync_mDNS = std::async(std::launch::async, [&mDNS]() {
    mDNS = platf::publish::start_managed(config::sunshine.enable_discovery);
  });

  std::unique_ptr<platf::deinit_t> upnp_unmap;
  auto sync_upnp = std::async(std::launch::async, [&upnp_unmap]() {
    upnp_unmap = upnp::start();
  });

  // FIXME: Temporary workaround: Simple-Web_server needs to be updated or replaced
  if (shutdown_event->peek()) {
    configThread.join();
    return lifetime::desired_exit_code;
  }

  std::thread httpThread {nvhttp::start};
  std::thread rtspThread {rtsp_stream::start};

  // End streams properly when the Mac is about to sleep, as from Apple menu > Sleep or a low
  // battery. Otherwise clients just see their stream freeze. The app keeps running, so a client
  // can resume once the Mac wakes.
  platf::on_system_will_sleep([]() {
    const auto sessions = rtsp_stream::get_sessions_snapshot();
    if (sessions.empty()) {
      return;
    }
    BOOST_LOG(info) << "The Mac is going to sleep; ending "sv << sessions.size() << " stream(s)"sv;
    for (const auto &session : sessions) {
      stream::session::graceful_stop(*session);
    }
    // Give the end-of-stream messages a moment to go out before the network sleeps.
    std::this_thread::sleep_for(1s);
  });

  // By default, closing a MacBook's lid ends its streams and quits the app: a Mac usually sleeps
  // when its lid closes. With lid_close_ends_streams off, the lid alone changes nothing, and the
  // streams last as long as macOS or another utility keeps the Mac awake. Sleep is handled above
  // either way. A stream that ends with the lid closed leaves the built-in display off until it
  // opens, so it's turned back on then.
  platf::watch_lid([]() {
    using platf::macos_display_policy::stream_role_e;
    const auto sessions = rtsp_stream::get_sessions_snapshot();
    std::vector<stream_role_e> roles;
    for (const auto &session : sessions) {
      const bool remote = stream::session::remote_role_match(*session, remote_session::role_e::monitor) ||
                          stream::session::remote_role_match(*session, remote_session::role_e::input);
      roles.push_back(remote ? stream_role_e::remote : stream_role_e::app);
    }
    const auto plan = platf::macos_display_policy::plan_lid_close(config::sunshine.lid_close_ends_streams, roles, proc::proc.running() > 0);
    if (!plan.quit_app && plan.end_streams.empty()) {
      if (!sessions.empty()) {
        BOOST_LOG(info) << "The lid was closed; streaming continues while the Mac stays awake (lid_close_ends_streams is off)"sv;
      }
      return;
    }
    if (plan.quit_app) {
      // As when an app exits, its clients are told the stream ended.
      BOOST_LOG(info) << "The lid was closed; quitting the app to end its stream (lid_close_ends_streams is on)"sv;
      proc::proc.terminate();
    }
    // The app's exit leaves Remote Monitor and Remote Input streams running on purpose, so they're
    // ended here, along with any stream when no app is running.
    if (!plan.end_streams.empty()) {
      BOOST_LOG(info) << "The lid was closed; ending "sv << plan.end_streams.size() << " stream(s) (lid_close_ends_streams is on)"sv;
    }
    for (const auto index : plan.end_streams) {
      stream::session::graceful_stop(*sessions[index]);
    }
  },
                   platf::macos_virtual_display::recover_disabled_displays);

  // AppKit only delivers events on the main thread, so it waits here instead: the menu bar and
  // the virtual display's display configuration both depend on them.
  platf::macos_virtual_display::recover_disabled_displays();
  platf::macos_virtual_display::watch_display_changes();
  platf::run_main_event_loop([&shutdown_event]() {
    return shutdown_event->peek();
  });

  // Wait for shutdown
  shutdown_phase_state.set(shutdown_phase::phase_e::waiting_for_shutdown_event);
  shutdown_event->view();
  // The signal handler only wakes main; start the owned watchdog here so it
  // never constructs threads or queues work from signal context.
  shutdown_deadline.arm();

  shutdown_phase_state.set(shutdown_phase::phase_e::http_thread_join);
  httpThread.join();
  shutdown_phase_state.set(shutdown_phase::phase_e::config_thread_join);
  configThread.join();
  shutdown_phase_state.set(shutdown_phase::phase_e::rtsp_thread_join);
  rtspThread.join();

  shutdown_phase_state.set(shutdown_phase::phase_e::steam_autosync_stop);
  platf::steam::autosync::stop();
  steam_autosync_guard.disable();

  shutdown_phase_state.set(shutdown_phase::phase_e::task_pool_stop);
  task_pool.stop();
  shutdown_phase_state.set(shutdown_phase::phase_e::task_pool_join);
  task_pool.join();
  runtime_teardown_guard.disable();

  // stop system tray
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  shutdown_phase_state.set(shutdown_phase::phase_e::system_tray_stop);
  system_tray::end_tray();
#endif

  shutdown_phase_state.set(shutdown_phase::phase_e::session_history_shutdown);
  session_history::shutdown();
  session_history_shutdown_guard.disable();

  shutdown_phase_state.set(shutdown_phase::phase_e::main_cleanup_return);
  return lifetime::desired_exit_code;
}
