/**
 * @file entry_handler.cpp
 * @brief Definitions for entry handling functions.
 */
// standard includes
#include <csignal>
#include <format>
#include <iostream>
#include <string_view>
#include <thread>

// local includes
#include "config.h"
#include "confighttp.h"
#include "entry_credentials.h"
#include "entry_handler.h"
#include "entry_metadata.h"
#include "globals.h"
#include "httpcommon.h"
#include "logging.h"
#include "network.h"
#include "platform/common.h"

extern "C" {
}

using namespace std::literals;

void launch_ui([[maybe_unused]] const std::optional<std::string> &path) {
  // Management is handled by the native macOS app rather than a browser Web UI.
#ifdef PROJECT_FQDN
  constexpr auto bundle_id = PROJECT_FQDN;
#else
  constexpr auto bundle_id = "io.github.Dey410.sunshine-enhanced";
#endif
  boost::filesystem::path working_dir;
  auto env = boost_process_shim::this_process::env();
  std::error_code ec;
  auto child = platf::run_command(false, false, std::string("open -b \"") + bundle_id + "\"", working_dir, env, nullptr, ec, nullptr);
  if (ec) {
    BOOST_LOG(warning) << "Couldn't open native app ["sv << bundle_id << "]: "sv << ec.message();
  } else {
    child.detach();
  }
}

namespace args {
  int creds(const char *name, int argc, char *argv[]) {
    return creds(
      name,
      argc,
      argv,
      help,
      [](const char *username, const char *password) {
        return http::save_user_creds(config::sunshine.credentials_file, username, password);
      }
    );
  }

  int help(const char *name) {
    logging::print_help(name);
    return 0;
  }

  int version() {
    // version was already logged at startup
    return 0;
  }

}  // namespace args

namespace lifetime {
  char **argv;
  std::atomic_int desired_exit_code;

  void exit_sunshine(int exit_code, bool async) {
    // Store the exit code of the first exit_sunshine() call
    int zero = 0;
    desired_exit_code.compare_exchange_strong(zero, exit_code);

    // Internal shutdown requests already run in ordinary thread context. Wake
    // main directly instead of synchronously executing the process signal
    // handler on an HTTP or tray thread. The latter performs logging and other
    // lock-taking work and can therefore stall the caller before shutdown is
    // ever published.
    if (mail::man) {
      mail::man->event<bool>(mail::shutdown)->raise(true);
    } else {
      // main() constructs process mail before any runtime caller can request
      // shutdown. Keep a startup fallback for defensive completeness.
      std::raise(SIGINT);
    }

    // Termination will happen asynchronously, but the caller may
    // have wanted synchronous behavior.
    while (!async) {
      std::this_thread::sleep_for(1s);
    }
  }

  void debug_trap() {
    std::raise(SIGTRAP);
    // If debug trap still doesn't work, abort
    abort();
  }

  char **get_argv() {
    return argv;
  }
}  // namespace lifetime

void log_publisher_data() {
  const auto log_lines = entry_metadata::publisher_log_lines({
    SUNSHINE_PUBLISHER_NAME,
    SUNSHINE_PUBLISHER_WEBSITE,
    SUNSHINE_PUBLISHER_ISSUE_URL,
  });
  for (const auto &line : log_lines) {
    BOOST_LOG(info) << line;
  }
}

