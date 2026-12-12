/**
 * @file src/platform/macos/misc.h
 * @brief Miscellaneous declarations for macOS platform.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

// platform includes
#include <CoreGraphics/CoreGraphics.h>

namespace video {
  struct config_t;
}

namespace platf {
  class display_t;

  bool is_screen_capture_allowed();

  /**
   * @brief A display that captures nothing and produces black frames, for Remote Input streams.
   */
  std::shared_ptr<display_t> black_display(const video::config_t &config);

  /**
   * @brief Set up this process's AppKit session once. Call on the main thread.
   * @details Display configuration and display-mode queries only work in an AppKit session.
   */
  void ensure_appkit_session();

  /**
   * @brief Run the AppKit event loop on the main thread until `should_exit` returns true.
   * @details Delivers menu bar events and display reconfiguration notifications. `should_exit`
   *          is checked at least twice a second.
   */
  void run_main_event_loop(const std::function<bool()> &should_exit);

  /**
   * @brief Whether Open at Login is on.
   * @details launchd then runs Sunshine Enhanced from login, and restarts it if it crashes. It's listed
   *          under Allow in the Background in System Settings > General > Login Items.
   */
  bool opens_at_login();

  /**
   * @brief Whether launchd started this process for Open at Login.
   */
  bool is_login_agent();

  /**
   * @brief Turn Open at Login on or off.
   * @details Turning it on starts the login agent, which then takes over from this process.
   *          Turning it off stops the login agent, so if this is it, a new copy of Sunshine Enhanced
   *          carries on. If the user turned Sunshine Enhanced off in System Settings, only they can turn
   *          it back on, so this opens Login Items for them.
   * @return `true` if Open at Login is now `enabled`.
   */
  bool set_opens_at_login(bool enabled);

  /**
   * @brief If Open at Login is on and this isn't the login agent, start the agent instead.
   * @details Keeps Sunshine Enhanced under launchd's care however it's opened.
   * @return `true` if this process should exit and leave it to the agent.
   */
  bool defer_to_login_agent();

  /**
   * @brief Make sure no other copy of Sunshine Enhanced runs alongside this one.
   * @details Waits for another copy to quit, as it does when handing over to or from the login
   *          agent. The login agent asks the other copy to quit first.
   * @param timeout How long to wait for another copy to quit.
   * @return `false` if another copy is still running.
   */
  bool acquire_instance_lock(std::chrono::milliseconds timeout);

  /**
   * @brief The power manager's current system capabilities.
   * @details `kIOPMSystemCapability*` flags. A dark wake lacks `kIOPMSystemCapabilityGraphics`.
   * @return The flags, or nothing if the power manager didn't report them.
   */
  std::optional<std::uint32_t> system_capabilities();

  /**
   * @brief Wake the Mac fully if it's asleep or in a dark wake, as a keypress would, and wait for a display to come on.
   * @details A client can connect while the Mac sleeps. Its network traffic only brings the Mac into
   *          a "dark wake", where sleeping displays send no frames and macOS keeps virtual displays
   *          that were released until the Mac fully wakes. A display can still look awake there
   *          (seen on macOS 27), so the power manager decides too. Returns right away on a Mac with
   *          no display connected.
   * @param timeout How long to wait for a display to come on.
   * @return `true` if a display is on and the Mac is fully awake.
   */
  bool wake_displays(std::chrono::milliseconds timeout = std::chrono::seconds {5});

  /// Request a wake even when the virtual main display is already awake.
  bool request_display_wake();

  /**
   * @brief Run `handler` whenever the Mac is about to sleep, before letting it sleep.
   * @details For ending streams properly: otherwise a client just sees its stream freeze. The
   *          handler runs on a background queue. Only the first call registers a handler.
   */
  void on_system_will_sleep(std::function<void()> handler);

  /**
   * @brief Run `closed` whenever a MacBook's lid goes from open to closed, and `opened` when it opens again.
   * @details The handlers run on a background queue. Only the first call registers them.
   */
  void watch_lid(std::function<void()> closed, std::function<void()> opened);

  /**
   * @brief Whether a MacBook's lid is closed right now. Always false on a Mac without one.
   */
  bool lid_closed();
}

namespace dyn {
  typedef void (*apiproc)();

  int load(void *handle, const std::vector<std::tuple<apiproc *, const char *>> &funcs, bool strict = true);
  void *handle(const std::vector<const char *> &libs);

}  // namespace dyn
