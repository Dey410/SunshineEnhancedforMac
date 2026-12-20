/**
 * @file src/platform/macos/virtual_display.h
 * @brief Declarations for the per-client virtual display on macOS.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// local includes
#include "src/config.h"

namespace video {
  struct config_t;
}

namespace remote_display_topology {
  struct mode_t;
  struct node_t;
}  // namespace remote_display_topology

/**
 * @brief Sunshine Enhanced's per-client virtual display on macOS, following the same settings as on Windows:
 *        virtual_display_mode, virtual_display_layout (plus Automatic, macOS's own), and dd.virtual_display_scale_percent.
 */
namespace platf::macos_virtual_display {
  /// Result of resolving a session's virtual display layout and how the client connected.
  struct resolved_layout_t {
    config::video_t::virtual_display_layout_e layout = config::video_t::virtual_display_layout_e::extended;
    std::string connection_path;  ///< Stable path key (`usb`, `this_mac`, `neighbor`, `router`, `beyond_network`, or empty).
  };

  /**
   * @brief Classify how a client reached this Mac without modifying display state.
   * @param client_address The client's address, as text.
   * @param usb Whether the client streams over USB.
   * @return Stable path key (`usb`, `this_mac`, `neighbor`, `router`, `beyond_network`, or empty).
   */
  std::string classify_connection_path(const std::string &client_address, bool usb);

  /**
   * @brief Resolve both the virtual display layout and how the client connected.
   * @param requested The layout the app, the client, or the configuration asks for.
   * @param client_address The client's address, as text.
   * @param usb Whether the client streams over USB.
   * @return The resolved layout and the classified connection path key.
   */
  resolved_layout_t resolve_layout_details(config::video_t::virtual_display_layout_e requested, const std::string &client_address, bool usb);

  /**
   * @brief The layout a client's virtual display gets: Automatic picks one from how the client connected.
   * @details A client that reached the Mac directly, over USB or from the Mac's own network, gets
   *          the extended layout. One behind a router, away from home, gets the exclusive layout.
   * @param requested The layout the app, the client, or the configuration asks for.
   * @param client_address The client's address, as text.
   * @param usb Whether the client streams over USB.
   * @return The requested layout, or for Automatic, the one picked.
   */
  config::video_t::virtual_display_layout_e resolve_layout(config::video_t::virtual_display_layout_e requested, const std::string &client_address, bool usb);

  /**
   * @brief Create (or share) the virtual display for a stream and apply its layout.
   * @details While several streams are active they share one display, sized and laid out for the
   *          first of them. In the extended layout, the display goes to the client's saved edge
   *          placement if configured, or back where the user last put it.
   * @param config The stream's video configuration (client resolution and refresh rate).
   * @param layout The layout, as resolve_layout() gives it.
   * @param client_uuid Optional paired client UUID used to look up saved relative edge placement.
   * @param wanted Whether the client asked for the virtual display (true) or a physical one (false);
   *        nullopt follows virtual_display_mode.
   * @return A handle that keeps the display alive, or nullptr when the virtual display is disabled,
   *         not wanted, or couldn't be created, in which case the stream uses the physical display.
   */
  std::shared_ptr<void> acquire(const video::config_t &config, config::video_t::virtual_display_layout_e layout, const std::string &client_uuid = {}, std::optional<bool> wanted = std::nullopt);

  /**
   * @brief Bring up the virtual display when a client launches a stream, before the encoder probe.
   * @details Mirrors the Windows display helper, which applies the client's display before probing.
   *          A Mac without a screen of its own (a headless Mac mini, a MacBook with the lid closed)
   *          otherwise has nothing to probe. The hold ends when the stream's session acquires the
   *          display, when end_launch_hold() is called, or after 30 seconds.
   * @param config The client's requested resolution and refresh rate.
   * @param layout The layout, as resolve_layout() gives it.
   * @param client_uuid Optional paired client UUID used to look up saved relative edge placement.
   * @param wanted As for acquire().
   */
  void hold_for_launch(const video::config_t &config, config::video_t::virtual_display_layout_e layout, const std::string &client_uuid = {}, std::optional<bool> wanted = std::nullopt);

  /**
   * @brief Release the hold from hold_for_launch(), if any: the session now holds the display,
   *        or the launch failed.
   */
  void end_launch_hold();

  /**
   * @brief Keep the current virtual display, and so the physical displays turned off, while a
   *        session is paused, as on Windows.
   * @details Ends when a stream takes the display over, end_pause_hold() is called, or the
   *          timeout passes. Does nothing without a virtual display.
   * @param timeout How long to keep it; zero keeps it until the hold ends otherwise.
   */
  void hold_for_pause(std::chrono::seconds timeout);

  /**
   * @brief Release the hold from hold_for_pause(), if any: the session resumed or ended.
   */
  void end_pause_hold();

  /**
   * @brief The virtual display that capture and input should target while one exists.
   */
  std::optional<std::uint32_t> active_display_id();

  /**
   * @brief Update the active virtual display's UI scale in-place without disconnecting active streams.
   * @param configured_percent Scale percent (`-1` automatic, or `>= 100`).
   * @return `true` if an active virtual display was updated.
   */
  bool apply_scale_percent(int configured_percent);

  /**
   * @brief Monotonic generation bumped whenever the active virtual display's scale changes in-place.
   */
  std::uint64_t scale_generation();

  /**
   * @brief Active virtual display's effective UI scale percentage (e.g. 200, 225), or 0 when none is active.
   */
  int active_scale_percent();

  /**
   * @brief Reposition the active extended virtual display using its client's saved relative edge placement.
   * @return `true` if an active extended virtual display was moved.
   */
  bool apply_saved_placement();

  /**
   * @name Remote Monitor displays
   * @brief One virtual display per Remote Monitor client, arranged by the remote display topology.
   * @details These are the remote_display_topology runtime callbacks. A Remote Monitor display is
   *          captured by its display ID, which is also its name in platf::display_names().
   * @{
   */
  bool remote_create_or_reclaim(const std::string &client_uuid, const std::string &client_label, const remote_display_topology::mode_t &mode);
  void remote_resolve_mode(const std::string &client_uuid, remote_display_topology::mode_t &mode);
  bool remote_apply_composed_topology(const std::vector<remote_display_topology::node_t> &composed);
  std::optional<std::string> remote_exact_capture_output(const std::string &client_uuid, const remote_display_topology::mode_t &mode);
  bool remote_remove_owned_display(const std::string &client_uuid);
  std::optional<std::pair<int, int>> remote_layout_size(const std::string &client_uuid, const remote_display_topology::mode_t &mode);

  /// The active displays other than Remote Monitor ones, which the topology arranges them around.
  std::vector<remote_display_topology::node_t> remote_baseline();

  /// Whether a display is one of the Remote Monitor displays.
  bool is_remote_display(std::uint32_t display_id);

  /// Whether a display is one of Sunshine Enhanced's virtual displays, made as an HDR display.
  bool is_hdr_display(std::uint32_t display_id);
  /** @} */

  /**
   * @brief Watch for displays coming and going, as when a MacBook's lid closes or opens.
   * @details While the exclusive layout is in effect, displays that come back on are turned off
   *          again once the changes settle, and Sunshine Enhanced's own displays keep the modes they were
   *          made with. In the extended layout, where the user moves the virtual display is
   *          remembered for later sessions. Call once at startup; the callback needs the main event loop.
   */
  void watch_display_changes();

  /**
   * @brief Whether the last display changes have settled and been dealt with.
   * @details Capture waits for this before deciding that its display changed for good.
   */
  bool display_changes_settled();

  /**
   * @brief Whether no virtual display is being removed, no display modes are being restored, and display changes have settled.
   * @details Turning the displays off after a client disconnects waits for this: removing the virtual
   *          display turns the physical displays back on and restores their modes, which would undo it.
   */
  bool display_restore_settled();

  /**
   * @brief Turn back on displays left off: by a previous run, or by a stream that ended with the lid closed.
   * @details Schedules the work on the main event loop. Does nothing while a virtual display is up, as
   *          during a stream or a paused session: removing it turns the displays back on.
   */
  void recover_disabled_displays();

  /// Value of argv[1] that runs the process as the helper restoring displays if the main process dies.
  inline constexpr std::string_view restore_watchdog_arg = "--macos-display-restore-watchdog";

  /**
   * @brief Entry point for the restore helper (argv: executable, restore_watchdog_arg, inherited lock fd, display ids...).
   * @return Process exit code.
   */
  int run_restore_watchdog(int argc, char *argv[]);
}  // namespace platf::macos_virtual_display
