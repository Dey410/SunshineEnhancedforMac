/**
 * @file src/platform/macos/display_policy.h
 * @brief CoreGraphics-independent decisions for lid transitions, the exclusive and extended layouts, capture recovery, and turning the displays off after a client disconnects.
 * @details Kept free of Apple frameworks so the unit tests can check them without displays.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace platf::macos_display_policy {
  using display_id_t = std::uint32_t;
  using clock = std::chrono::steady_clock;

  enum class stream_role_e {
    app,  ///< A stream of the launched app, or of the desktop; ends when the app exits.
    remote,  ///< A Remote Monitor or Remote Input stream, which outlives the app on purpose.
  };

  struct lid_close_plan_t {
    bool quit_app = false;  ///< Quit the app, which ends its streams as when it exits.
    std::vector<std::size_t> end_streams;  ///< Indexes of the streams to end directly.
  };

  /**
   * @brief What closing the lid should do.
   * @param end_streams_on_lid_close The lid_close_ends_streams setting. When it's off, streams keep
   *        going for as long as the Mac stays awake, which is up to macOS or another utility.
   * @param streams The roles of the streams in progress.
   * @param app_running Whether a launched app is running.
   */
  lid_close_plan_t plan_lid_close(bool end_streams_on_lid_close, const std::vector<stream_role_e> &streams, bool app_running);

  struct exclusive_plan_t {
    std::vector<display_id_t> turn_off;  ///< Displays that are on but shouldn't be.
    std::vector<display_id_t> newly_tracked;  ///< Of those, the ones this session hasn't turned off before.
  };

  /**
   * @brief Which displays to turn off so only the stream's displays stay on, as the exclusive layout asks.
   * @details Displays come back on by themselves: reopening a MacBook's lid brings back the built-in
   *          display, and one plugged in during the session turns on.
   * @param active The displays that are on.
   * @param keep_on The stream's virtual display and the Remote Monitor displays, which belong to clients.
   * @param tracked The displays this session already turned off, and will turn back on when it ends.
   * @param defer_untracked Leave displays this session hasn't turned off before alone for now, as while a
   *        Remote Monitor is being made: until it's published, its display looks like any other.
   */
  exclusive_plan_t plan_exclusive_layout(const std::vector<display_id_t> &active, const std::vector<display_id_t> &keep_on, const std::vector<display_id_t> &tracked, bool defer_untracked = false);

  // A stable sidecar inode, separate from the atomically replaced marker. A spawned
  // helper inherits the open file description so a crash never opens a handoff gap.
  class restore_lock_t {
  public:
    explicit restore_lock_t(int inherited = -1): descriptor(inherited) {}
    void release();
    restore_lock_t(const restore_lock_t &) = delete;
    restore_lock_t &operator=(const restore_lock_t &) = delete;
    ~restore_lock_t();
    bool try_acquire(const std::filesystem::path &path);
    int fd() const { return descriptor; }

  private:
    int descriptor = -1;
  };

  /// Spawn with the control pipe as stdin and the inherited lock descriptor in argv[2].
  int spawn_restore_helper(int &pid, const char *executable, std::string_view mode, int lock_fd, int pipe_fd, const std::vector<display_id_t> &ids);

  // The first attempt runs under the inherited lock. Only a fresh marker
  // read under a newly acquired lock can authorize subsequent attempts.
  void restore_with_backoff(restore_lock_t &lock, const std::filesystem::path &lock_path,
                            std::vector<display_id_t> ids,
                            const std::function<std::vector<display_id_t>()> &read_marker,
                            const std::function<bool(const std::vector<display_id_t> &)> &restore,
                            const std::function<void(std::chrono::seconds)> &wait);

  /// The restore helper, which turns the displays back on if Sunshine Enhanced exits without doing so.
  struct restore_helper_t {
    int pid = -1;
    int fd = -1;  ///< Write end of the helper's stdin; EOF without "done" makes it restore.

    bool running() const {
      return pid > 0 && fd >= 0;
    }
  };

  /**
   * @brief How the safeguards and the displays are changed, so the order they change in can be tested.
   * @details The marker lists the displays the next launch turns back on; the helper turns them back
   *          on if Sunshine Enhanced dies.
   */
  struct safeguard_ops_t {
    std::function<bool(const std::vector<display_id_t> &ids)> write_marker;  ///< Returns whether the marker was written.
    std::function<void()> remove_marker;
    std::function<restore_helper_t(const std::vector<display_id_t> &ids)> start_helper;  ///< Not running() if it couldn't start.
    std::function<void(restore_helper_t &helper, bool displays_restored)> stop_helper;
    std::function<bool(const std::vector<display_id_t> &ids)> turn_off;
  };

  enum class cover_result_e {
    turned_off,  ///< The displays are off, and both safeguards cover them.
    safeguards_failed,  ///< Nothing was turned off; the safeguards are as they were.
    turn_off_failed,  ///< Marker rolled back. A previously unguarded marker keeps the new helper.
  };

  /**
   * @brief Point both safeguards at `covered`, then turn `turn_off` off.
   * @details Nothing is turned off until the marker is written and the new helper runs. The current
   *          helper is kept until the displays are off, so some helper always covers every display
   *          that's off, and it's kept for good if anything fails.
   * @param helper The current helper, covering `previously_covered`; replaced on success.
   * @param previously_covered The displays already off, which the safeguards already cover.
   * @param covered `previously_covered` and the displays about to be turned off.
   * @param turn_off The displays to turn off now.
   */
  cover_result_e cover_and_turn_off(const safeguard_ops_t &ops, restore_helper_t &helper, const std::vector<display_id_t> &previously_covered, const std::vector<display_id_t> &covered, const std::vector<display_id_t> &turn_off);

  /// How turn_back_on() reads and changes the displays, so a slow display can be tested.
  struct turn_on_ops_t {
    std::function<bool(display_id_t id)> is_active;  ///< Whether macOS lists it as on.
    std::function<bool(display_id_t id)> is_gone;  ///< Whether it was removed since it was turned off.
    std::function<bool(display_id_t id)> is_asleep;
    std::function<void()> wake;
    std::function<bool(display_id_t id)> enable;  ///< Asks macOS to turn it on; returns what macOS answered.
    std::function<bool(const std::function<bool()> &done, std::chrono::milliseconds timeout)> wait;  ///< Whether done() came true in time.
  };

  /**
   * @brief How long turn_back_on() gives displays to come back on.
   * @details An external monitor can take seconds to wake: a 4K monitor on a Mac mini came on 6.3 s
   *          after it was asked to (macOS 27).
   */
  constexpr std::chrono::milliseconds turn_on_timeout {15'000};

  /**
   * @brief Turn displays back on, and wait until they are.
   * @details Judged by the displays, not by macOS's answer: a monitor that's slow to wake can fail the
   *          request yet come on seconds later, and a request made while displays are reconfiguring
   *          can do nothing. Each display that's off is asked once; any still off two thirds of the way
   *          through `timeout` are asked again. Displays already on are left alone, and a display
   *          that's been removed counts as back.
   * @return Whether every display is awake or gone. Allow an extra 5 s for wake after enabling.
   */
  bool turn_back_on(const turn_on_ops_t &ops, const std::vector<display_id_t> &ids, std::chrono::milliseconds timeout = turn_on_timeout);

  /// A display's size: in points, which desktop coordinates use, and in pixels, which get captured.
  struct display_size_t {
    int width = 0;  ///< In points.
    int height = 0;  ///< In points.
    int pixel_width = 0;  ///< In pixels.
    int pixel_height = 0;  ///< In pixels.
    bool hidpi = false;  ///< Retina: two pixels per point.
  };

  /**
   * @brief The scale a virtual display draws text and controls at, from Sunshine Enhanced's display scale setting.
   * @details -1 (resolution-based) picks 200% above 1920x1200, where a standard-density desktop
   *          would have tiny text (phones at native resolution, 1440p, 4K), and 100% otherwise; 0
   *          keeps macOS's default for a new display, 100%. Any other setting is the scale itself.
   * @param configured_percent The setting: -1, 0, or a percentage.
   * @param width The requested mode's width in pixels.
   * @param height The requested mode's height in pixels.
   * @return The scale in percent, at least 100.
   */
  int scale_percent(int configured_percent, int width, int height);

  /**
   * @brief The size of a virtual display made for a requested mode.
   * @details Above 100%, the display is Retina and looks like the requested size divided by the
   *          scale: 200% is half the pixels in points, and 250% makes everything a quarter larger
   *          again. Its backing store, which is captured, is twice its points, as on any Retina
   *          display. Below 200% that is larger than the requested mode and above 200% smaller, so
   *          the capture scales it to the stream's size, as a Mac does to its built-in display for
   *          a More Space or Larger Text setting.
   * @param width The requested mode's width in pixels.
   * @param height The requested mode's height in pixels.
   * @param percent The scale, from scale_percent().
   * @return The display's size in points and in pixels.
   */
  display_size_t virtual_display_size(int width, int height, int percent);

  /// The power manager's graphics capability (`kIOPMSystemCapabilityGraphics`), which a dark wake lacks.
  constexpr std::uint32_t graphics_capability = 0x02;

  /**
   * @brief Whether the Mac needs waking, as a keypress would, before a stream captures.
   * @details A client connecting to a sleeping Mac only brings it into a dark wake. There a display
   *          can still look awake (seen on macOS 27), so the power manager's capabilities decide too.
   * @param displays_look_awake Whether a display is active and the main display isn't asleep.
   * @param system_capabilities The power manager's current capabilities, if it reported them.
   * @return Whether to wake the Mac.
   */
  bool needs_wake(bool displays_look_awake, std::optional<std::uint32_t> system_capabilities);

  /**
   * @brief The first serial no display uses, starting from the preferred one.
   * @param preferred The serial macOS remembers the display's settings by.
   * @param in_use The serials of Sunshine Enhanced's displays that macOS still has.
   * @return `preferred` if no display uses it, else the first free variant of it, which differs in
   *         the top byte.
   */
  std::uint32_t free_serial(std::uint32_t preferred, const std::vector<std::uint32_t> &in_use);

  /// What make_with_free_serial() does to displays, so the tests can check it without any.
  struct serial_ops_t {
    std::function<bool(std::uint32_t serial)> make;  ///< Returns whether macOS made a display with this serial.
    std::function<std::vector<std::uint32_t>()> serials_in_use;  ///< Of Sunshine Enhanced's displays that macOS still has.
    std::function<void()> wake;  ///< Fully wakes the Mac, which lets macOS remove the displays released during a dark wake.
    std::function<bool(const std::function<bool()> &done)> wait;  ///< Returns whether `done` came true before a timeout.
  };

  /**
   * @brief Make a virtual display with its serial, or with another if macOS still has a display with it.
   * @details macOS refuses to make a display with the serial of one it still has, and it keeps a
   *          display released during a dark wake until the Mac fully wakes (seen on macOS 27). So
   *          this wakes the Mac and waits for the old display to go. If it stays, the new display
   *          gets another serial, and macOS treats it as a display it hasn't seen before.
   * @param serial The display's own serial.
   * @param ops What to do to displays.
   * @return The serial of the display made, or nothing if macOS refused it.
   */
  std::optional<std::uint32_t> make_with_free_serial(std::uint32_t serial, const serial_ops_t &ops);

  /// The display a stream's touch port names (its output name is the display ID), if it names one.
  std::optional<display_id_t> parse_display_identity(std::string_view output_name);

  /**
   * @brief The display a stream's pointer, touch, and pen input goes to.
   * @details A Remote Monitor stream's input belongs to its own display, wherever that display is now.
   *          Every other stream's goes to the streamed display, which can change as streams come and go.
   * @param stream_display The display the stream captures, from its touch port.
   * @param is_remote_display Whether a display is a Remote Monitor display that still exists.
   * @param streamed_display The game's virtual display, or else the configured display.
   */
  display_id_t pointer_display(std::optional<display_id_t> stream_display, const std::function<bool(display_id_t)> &is_remote_display, display_id_t streamed_display);

  /**
   * @brief Allows at most `limit` attempts within any `window`, to keep automatic fixes from looping.
   * @details Not thread-safe; callers hold their own lock.
   */
  class attempt_budget_t {
  public:
    attempt_budget_t(std::size_t limit, clock::duration window);

    /// Record an attempt at `now` if the budget allows one. Returns whether it did.
    bool try_spend(clock::time_point now);

    void reset();

  private:
    std::size_t limit;
    clock::duration window;
    std::deque<clock::time_point> attempts;
  };

  /**
   * @brief Notices when a captured display stays offline, as a MacBook's built-in display does with the lid closed.
   * @details A display can drop offline for a moment while macOS rearranges displays, so it only counts
   *          as lost after `grace`. Offline isn't asleep: an asleep display stays online.
   */
  class display_presence_t {
  public:
    explicit display_presence_t(clock::duration grace);

    /// Returns true once the display has been offline for at least the grace period.
    bool lost(bool online, clock::time_point now);

  private:
    clock::duration grace;
    std::optional<clock::time_point> offline_since;
  };

  /// A point in the arrangement of displays, in points, with (0, 0) at the main display's top left.
  struct point_t {
    int x = 0;  ///< Rightward.
    int y = 0;  ///< Downward.

    /// Compares both coordinates.
    bool operator==(const point_t &) const = default;
  };

  /// A display's place in the arrangement.
  struct placed_display_t {
    display_id_t id = 0;  ///< The display.
    point_t origin;  ///< Its top left.

    /// Compares the display and its place.
    bool operator==(const placed_display_t &) const = default;
  };

  /**
   * @brief Where the user put the virtual display, against a physical display (its anchor) that's on beside it.
   * @details The extended layout puts the virtual display back there in later sessions.
   */
  struct remembered_position_t {
    std::string anchor;  ///< The physical display's identity, without spaces.
    point_t offset;  ///< The virtual display's top left, less the anchor's.
    bool main = false;  ///< Whether the virtual display was the main display, the one with the menu bar.

    /// Compares every field.
    bool operator==(const remembered_position_t &) const = default;
  };

  /**
   * @brief Read positions saved by format_positions().
   * @param text One position a line. Lines that can't be read are skipped.
   * @return The positions.
   */
  std::vector<remembered_position_t> parse_positions(std::string_view text);

  /**
   * @brief Write positions for parse_positions() to read.
   * @param positions The positions.
   * @return One position a line: anchor, x and y offsets, and 1 if the virtual display was main.
   */
  std::string format_positions(const std::vector<remembered_position_t> &positions);

  /**
   * @brief Remember a position, replacing the one against the same anchor.
   * @param positions The positions so far.
   * @param position The new position.
   * @return Whether the positions changed.
   */
  bool remember_position(std::vector<remembered_position_t> &positions, const remembered_position_t &position);

  /**
   * @brief The remembered position against an anchor.
   * @param positions The positions.
   * @param anchor The anchor's identity.
   * @return The position, or nullopt when none was remembered against the anchor.
   */
  std::optional<remembered_position_t> position_against(const std::vector<remembered_position_t> &positions, std::string_view anchor);

  /**
   * @brief Where the virtual display is, against an anchor.
   * @param arrangement Where every active display is.
   * @param virtual_display The virtual display.
   * @param anchor The anchor.
   * @param anchor_identity The anchor's identity, to remember the position under.
   * @return The position, or nullopt when either display isn't in the arrangement.
   */
  std::optional<remembered_position_t> observe_position(const std::vector<placed_display_t> &arrangement, display_id_t virtual_display, display_id_t anchor, std::string anchor_identity);

  /**
   * @brief The moves that put the virtual display back at a remembered position.
   * @details As the main display, the virtual display goes to (0, 0) and the other displays move
   *          with the anchor; otherwise only the virtual display moves. macOS closes any gap or
   *          overlap the moves leave, as when the virtual display's size changed.
   * @param arrangement Where every active display is.
   * @param virtual_display The virtual display.
   * @param anchor The anchor.
   * @param position The remembered position.
   * @return The displays to move and where to, none when they're already in place or either display isn't in the arrangement.
   */
  std::vector<placed_display_t> moves_to_position(const std::vector<placed_display_t> &arrangement, display_id_t virtual_display, display_id_t anchor, const remembered_position_t &position);
  /// A display's dimensions, refresh rate, and HDR state for detecting macOS resets across display transitions.
  struct display_mode_snapshot_t {
    std::size_t pixel_width = 0;
    std::size_t pixel_height = 0;
    std::size_t width = 0;
    std::size_t height = 0;
    double refresh_hz = 0.0;
    std::optional<bool> hdr_enabled;
  };

  /**
   * @brief Whether two display mode snapshots have the same pixel size, point size, and refresh rate.
   */
  bool same_display_mode(const display_mode_snapshot_t &a, const display_mode_snapshot_t &b);

  /**
   * @brief Whether a display's HDR state changed from a saved snapshot and should be restored.
   */
  bool hdr_state_drifted(std::optional<bool> saved, std::optional<bool> current);

  /**
   * @brief Whether a stream's end should turn the Mac's displays off, as display_off_on_client_disconnect asks.
   * @details Only when the client went away (it disconnected, stopped answering, or was disconnected
   *          from the web UI) and no other stream is left. The host ending a stream, as when the app
   *          exits, the lid closes, or the Mac goes to sleep, leaves the displays alone. A paused
   *          session counts: the game still running doesn't keep the screen on.
   * @param enabled The display_off_on_client_disconnect setting.
   * @param last_stream Whether this was the last stream running.
   * @param client_disconnected Whether the stream ended because its client went away.
   */
  bool display_off_after_stream(bool enabled, bool last_stream, bool client_disconnected);

  /**
   * @brief Whether the Mac's own keyboard, mouse, or trackpad was used since the client disconnected.
   * @details Input from the client stops when it disconnects. Releasing the keys and buttons it held
   *          can still post events just after, so input in the first second doesn't count.
   * @param input_idle How long since the last input event, as the HID system reports it.
   * @param since_disconnect How long since the client disconnected.
   */
  bool local_input_since_disconnect(clock::duration input_idle, clock::duration since_disconnect);

  /// What display_off_after_disconnect_t says to do next.
  enum class display_off_step_e {
    wait,  ///< Check again later.
    turn_off,  ///< Turn the displays off, and keep checking: removing the paused session's virtual display turns them back on.
    turn_off_and_finish,  ///< Turn the displays off; nothing is left to turn them back on.
    cancel,  ///< Stop: someone is using the Mac or streaming again, or the setting was turned off.
  };

  /// What display_off_after_disconnect_t goes by, read about once a second.
  struct display_off_inputs_t {
    clock::time_point now;
    bool enabled = true;  ///< The display_off_on_client_disconnect setting, which can be turned off meanwhile.
    bool stream_running = false;  ///< A stream is running again: it wakes the displays, and its own end decides again.
    bool launch_pending = false;  ///< A client is starting a stream.
    bool local_input = false;  ///< From local_input_since_disconnect().
    bool virtual_display_up = false;  ///< A virtual display is still up, kept for a paused session.
    bool displays_settled = false;  ///< No virtual display is being removed, no display modes are being restored, and display changes have settled.
  };

  /**
   * @brief Turns the displays off a little after the last stream ends because its client disconnected.
   * @details Waits `grace` after the disconnect, so a client that reconnects right away doesn't find
   *          the screen off (and locked, when Lock Screen settings lock it with the display), and
   *          until the displays have been settled for `quiet`: removing the virtual display turns the
   *          physical displays back on and restores their modes, which would undo turning them off.
   *          While a paused session keeps its virtual display, the displays are turned off once, and
   *          again after the virtual display goes. A stream running again, local input, or turning
   *          the setting off cancels it.
   */
  class display_off_after_disconnect_t {
  public:
    static constexpr clock::duration grace = std::chrono::seconds {10};
    static constexpr clock::duration quiet = std::chrono::seconds {2};

    /// @param disconnected_at When the last stream ended.
    explicit display_off_after_disconnect_t(clock::time_point disconnected_at);

    /// What to do now.
    display_off_step_e next(const display_off_inputs_t &inputs);

  private:
    clock::time_point disconnected_at;
    std::optional<clock::time_point> settled_since;
    bool turned_off_while_held = false;
  };
}  // namespace platf::macos_display_policy
