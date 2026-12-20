/**
 * @file src/platform/macos/virtual_display.mm
 * @brief Per-client virtual display for macOS.
 *
 * macOS has no public API for virtual displays, so this uses the private CGVirtualDisplay classes
 * (as BetterDisplay, DeskPad, and Chromium's tests do), and the private CGSConfigureDisplayEnabled
 * to turn physical displays off for the exclusive layout. Both are looked up at runtime, so if a
 * macOS release removes them, streams fall back to the physical display instead of failing.
 *
 * Display configuration and display-mode queries only work in a process with an AppKit session,
 * which main() provides by running the AppKit event loop on the main thread.
 *
 * macOS does not turn a display back on when the process that turned it off dies, even with
 * app-only configuration scope (verified on macOS 27). The exclusive layout therefore keeps two
 * safeguards: a helper process that turns the displays back on if Sunshine Enhanced exits without doing
 * so, and a marker file of turned-off displays that the next launch restores.
 *
 * Displays can come back on during a session: reopening a MacBook's lid brings back its built-in
 * display, and a monitor plugged in turns on. While the exclusive layout is active, a display
 * reconfiguration callback notices these and, once the changes settle, turns them off again,
 * updating both safeguards first. Sunshine Enhanced's own displays are put back in the modes they were
 * made with if macOS changes them as displays come and go.
 *
 * In the extended layout the same callback notices the user moving displays, and remembers where
 * the virtual display went against a physical display beside it. The next extended session puts
 * it back there, so it no longer depends on macOS recognizing the display.
 */
// standard includes
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

// platform includes
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <sys/wait.h>
#include <unistd.h>

// local includes
#include "connection_path.h"
#include "display_policy.h"
#include "misc.h"
#include "native_host.h"
#include "src/config.h"
#include "src/logging.h"
#include "src/platform/common.h"
#include "src/remote_display_topology.h"
#include "src/utility.h"
#include "src/video.h"
#include "virtual_display.h"

// Private CoreGraphics interfaces (macOS 11+), instantiated through NSClassFromString().
@interface CGVirtualDisplayDescriptor: NSObject
@property (retain, nonatomic) dispatch_queue_t queue;
@property (retain, nonatomic) NSString *name;
@property (nonatomic) unsigned int maxPixelsHigh;
@property (nonatomic) unsigned int maxPixelsWide;
@property (nonatomic) CGSize sizeInMillimeters;
@property (nonatomic) unsigned int serialNum;
@property (nonatomic) unsigned int productID;
@property (nonatomic) unsigned int vendorID;
@property (nonatomic) CGPoint redPrimary;
@property (nonatomic) CGPoint greenPrimary;
@property (nonatomic) CGPoint bluePrimary;
@property (nonatomic) CGPoint whitePoint;
@property (copy, nonatomic) void (^terminationHandler)(id, id);
@end

@interface CGVirtualDisplayMode: NSObject
- (instancetype)initWithWidth:(unsigned int)width height:(unsigned int)height refreshRate:(double)refreshRate;
// Newer macOS only; check with instancesRespondToSelector: first.
- (instancetype)initWithWidth:(unsigned int)width height:(unsigned int)height refreshRate:(double)refreshRate transferFunction:(unsigned int)transferFunction;
@end

@interface CGVirtualDisplaySettings: NSObject
@property (retain, nonatomic) NSArray *modes;
@property (nonatomic) unsigned int hiDPI;
@end

@interface CGVirtualDisplay: NSObject
@property (readonly, nonatomic) unsigned int displayID;
- (instancetype)initWithDescriptor:(CGVirtualDisplayDescriptor *)descriptor;
- (BOOL)applySettings:(CGVirtualDisplaySettings *)settings;
@end

using namespace std::literals;

namespace platf::macos_virtual_display {
  namespace {
    using configure_display_enabled_fn = CGError (*)(CGDisplayConfigRef, CGDirectDisplayID, bool);
    using display_supports_hdr_fn = bool (*)(CGDirectDisplayID);
    using display_is_hdr_enabled_fn = bool (*)(CGDirectDisplayID);
    using display_set_hdr_enabled_fn = void (*)(CGDirectDisplayID, bool);

    // A stable identity lets macOS remember the virtual display's arrangement between sessions.
    constexpr unsigned int vendor_id = 0x5650;  // "VP"
    constexpr unsigned int product_id = 0x0001;
    constexpr unsigned int serial_number = 0x0001;

    // A mode's transfer function, on macOS versions that take one. 1 makes the display HDR: macOS
    // then gives it EDR headroom, as it does an HDR monitor. 0, the default, is SDR. The values are
    // undocumented; these were found by testing on macOS 27.
    constexpr unsigned int hdr_transfer_function = 1;

    /**
     * @brief Whether this macOS can make an HDR virtual display and capture it in HDR.
     * @details Capturing HDR needs ScreenCaptureKit's HDR capture, from macOS 15.
     */
    bool can_make_hdr() {
      if (@available(macOS 15.0, *)) {
        return [NSClassFromString(@"CGVirtualDisplayMode") instancesRespondToSelector:@selector(initWithWidth:height:refreshRate:transferFunction:)];
      }
      return false;
    }

    configure_display_enabled_fn configure_display_enabled() {
      static const auto fn = reinterpret_cast<configure_display_enabled_fn>(dlsym(RTLD_DEFAULT, "CGSConfigureDisplayEnabled"));
      return fn;
    }

    // CoreDisplay/SkyLight private HDR toggles, looked up at runtime so a future macOS removal
    // degrades cleanly to mode-only restoration.
    void *core_display_handle() {
      static void *handle = []() -> void * {
        if (void *h = dlopen("/System/Library/Frameworks/CoreDisplay.framework/CoreDisplay", RTLD_LAZY)) {
          return h;
        }
        return dlopen("/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight", RTLD_LAZY);
      }();
      return handle;
    }

    bool display_supports_hdr(const CGDirectDisplayID id) {
      static const auto fn = []() -> display_supports_hdr_fn {
        void *h = core_display_handle();
        if (auto p = h ? dlsym(h, "CoreDisplay_Display_SupportsHDRMode") : nullptr) {
          return reinterpret_cast<display_supports_hdr_fn>(p);
        }
        if (auto p = dlsym(RTLD_DEFAULT, "SLSDisplaySupportsHDRMode")) {
          return reinterpret_cast<display_supports_hdr_fn>(p);
        }
        return nullptr;
      }();
      return fn ? fn(id) : false;
    }

    std::optional<bool> display_hdr_enabled(const CGDirectDisplayID id) {
      static const auto fn = []() -> display_is_hdr_enabled_fn {
        void *h = core_display_handle();
        if (auto p = h ? dlsym(h, "CoreDisplay_Display_IsHDRModeEnabled") : nullptr) {
          return reinterpret_cast<display_is_hdr_enabled_fn>(p);
        }
        if (auto p = dlsym(RTLD_DEFAULT, "SLSDisplayIsHDRModeEnabled")) {
          return reinterpret_cast<display_is_hdr_enabled_fn>(p);
        }
        return nullptr;
      }();
      if (!fn || !display_supports_hdr(id)) {
        return std::nullopt;
      }
      return fn(id);
    }

    bool set_display_hdr_enabled(const CGDirectDisplayID id, const bool enabled) {
      static const auto fn = []() -> display_set_hdr_enabled_fn {
        void *h = core_display_handle();
        if (auto p = h ? dlsym(h, "CoreDisplay_Display_SetHDRModeEnabled") : nullptr) {
          return reinterpret_cast<display_set_hdr_enabled_fn>(p);
        }
        if (auto p = dlsym(RTLD_DEFAULT, "SLSDisplaySetHDRModeEnabled")) {
          return reinterpret_cast<display_set_hdr_enabled_fn>(p);
        }
        return nullptr;
      }();
      if (!fn || !display_supports_hdr(id)) {
        return false;
      }
      fn(id, enabled);
      return true;
    }

    dispatch_queue_t reconcile_queue();
    std::atomic<std::uint64_t> restore_follow_up_generation {0};
    std::atomic<std::uint64_t> restore_follow_up_done {0};  ///< The last generation whose follow-up ran.
    std::atomic<int> removals_in_progress {0};  ///< Virtual displays being removed, which turns the physical displays back on.
    std::atomic<bool> awaiting_wake {false};  ///< Displays a removed virtual display turned back on are still off or asleep.

    // For the restore helper, which has no event loop of its own.
    void pump_events(const std::chrono::milliseconds duration) {
      NSDate *until = [NSDate dateWithTimeIntervalSinceNow:duration.count() / 1000.0];
      while (until.timeIntervalSinceNow > 0) {
        @autoreleasepool {
          NSEvent *event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:until inMode:NSDefaultRunLoopMode dequeue:YES];
          if (event) {
            [NSApp sendEvent:event];
          }
        }
      }
    }

    bool wait_until(const std::function<bool()> &condition, const std::chrono::milliseconds timeout) {
      const auto deadline = std::chrono::steady_clock::now() + timeout;
      while (!condition()) {
        if (std::chrono::steady_clock::now() >= deadline) {
          return false;
        }
        std::this_thread::sleep_for(50ms);
      }
      return true;
    }

    /// wait_until() for the restore helper, which delivers its own AppKit events while it waits.
    bool pump_until(const std::function<bool()> &condition, const std::chrono::milliseconds timeout) {
      const auto deadline = std::chrono::steady_clock::now() + timeout;
      while (!condition()) {
        if (std::chrono::steady_clock::now() >= deadline) {
          return false;
        }
        pump_events(50ms);
      }
      return true;
    }

    std::vector<CGDirectDisplayID> display_list(CGError (*list)(uint32_t, CGDirectDisplayID *, uint32_t *)) {
      std::vector<CGDirectDisplayID> ids(32);
      uint32_t count = 0;
      if (list(static_cast<uint32_t>(ids.size()), ids.data(), &count) != kCGErrorSuccess) {
        return {};
      }
      ids.resize(count);
      return ids;
    }

    bool is_active(const CGDirectDisplayID id) {
      const auto active = display_list(CGGetActiveDisplayList);
      return std::find(active.begin(), active.end(), id) != active.end();
    }

    /**
     * @brief Whether a display is one of Sunshine Enhanced's own virtual displays.
     * @details They carry Sunshine Enhanced's vendor and product from the moment macOS makes them, so a
     *          Remote Monitor that's still coming online is never taken for a physical display.
     */
    bool is_own_display(const CGDirectDisplayID id) {
      return CGDisplayVendorNumber(id) == vendor_id && CGDisplayModelNumber(id) == product_id;
    }

    // The serials of Sunshine Enhanced's displays that macOS still has, including ones released during a
    // dark wake, which it keeps until the Mac fully wakes.
    std::vector<std::uint32_t> own_serials() {
      std::vector<std::uint32_t> serials;
      for (const auto id : display_list(CGGetOnlineDisplayList)) {
        if (CGDisplayVendorNumber(id) == vendor_id && CGDisplayModelNumber(id) == product_id) {
          serials.push_back(CGDisplaySerialNumber(id));
        }
      }
      return serials;
    }

    // A display that no longer exists, such as another app's virtual display removed while it was
    // turned off, reports this vendor. A display that's only turned off keeps its real one.
    bool is_gone(const CGDirectDisplayID id) {
      return CGDisplayVendorNumber(id) == 0xFFFFFFFF;
    }

    std::filesystem::path marker_path() {
      return platf::appdata() / "macos_displays_turned_off";
    }

    /// Replaces a file whole, so a failed write never leaves part of it behind.
    bool write_atomically(const std::filesystem::path &path, const std::string &contents) {
      auto temporary = path;
      temporary += ".tmp";
      {
        std::ofstream file {temporary};
        file << contents;
        file.flush();
        if (!file) {
          BOOST_LOG(warning) << "Virtual display: couldn't write "sv << temporary.string();
          return false;
        }
      }
      std::error_code ec;
      std::filesystem::rename(temporary, path, ec);
      if (ec) {
        BOOST_LOG(warning) << "Virtual display: couldn't write "sv << path.string() << ": "sv << ec.message();
        std::filesystem::remove(temporary, ec);
        return false;
      }
      return true;
    }

    bool write_marker(const std::vector<CGDirectDisplayID> &ids) {
      std::string contents;
      for (const auto id : ids) {
        contents += std::to_string(id) + '\n';
      }
      return write_atomically(marker_path(), contents);
    }

    std::vector<CGDirectDisplayID> read_marker() {
      std::vector<CGDirectDisplayID> ids;
      std::ifstream file {marker_path()};
      for (CGDirectDisplayID id; file >> id;) {
        ids.push_back(id);
      }
      return ids;
    }

    void remove_marker() {
      std::error_code ec;
      std::filesystem::remove(marker_path(), ec);
    }

    // Session scope, so the change doesn't depend on this process staying alive.
    bool set_displays_enabled(const std::vector<CGDirectDisplayID> &ids, const bool enabled) {
      const auto configure = configure_display_enabled();
      CGDisplayConfigRef config;
      if (!configure || CGBeginDisplayConfiguration(&config) != kCGErrorSuccess) {
        return false;
      }
      for (const auto id : ids) {
        configure(config, id, enabled);
      }
      return CGCompleteDisplayConfiguration(config, kCGConfigureForSession) == kCGErrorSuccess;
    }

    using wait_fn = std::function<bool(const std::function<bool()> &, std::chrono::milliseconds)>;

    /**
     * @brief Turn displays back on and wait until they are, as macos_display_policy::turn_back_on() decides.
     * @param wait How to wait: wait_until(), or pump_until() in the restore helper, which has no event loop.
     */
    bool turn_on(const std::vector<CGDirectDisplayID> &ids, const wait_fn &wait = wait_until) {
      return macos_display_policy::turn_back_on(
        {
          .is_active = is_active,
          .is_gone = is_gone,
          .is_asleep = [](auto id) { return CGDisplayIsAsleep(id); },
          .wake = [] { platf::request_display_wake(); },
          .enable = [](const CGDirectDisplayID id) {
            return set_displays_enabled({id}, true);
          },
          .wait = wait,
        },
        ids
      );
    }

    std::string format_ids(const std::vector<CGDirectDisplayID> &ids) {
      std::string result;
      for (const auto id : ids) {
        result += (result.empty() ? ""s : ", "s) + std::to_string(id);
      }
      return result;
    }

    /**
     * @brief Split off a closed MacBook's built-in display, which can't be turned on until the lid opens.
     * @details Once turned off, it comes back on by itself when the lid opens (seen on macOS 27), but it
     *          stays in the marker in case it doesn't. CGDisplayIsOnline() can't tell: macOS reports a
     *          display that's only turned off as offline too.
     */
    std::pair<std::vector<CGDirectDisplayID>, std::vector<CGDirectDisplayID>> split_offline(const std::vector<CGDirectDisplayID> &ids) {
      std::pair<std::vector<CGDirectDisplayID>, std::vector<CGDirectDisplayID>> result;
      const bool lid_closed = platf::lid_closed();
      for (const auto id : ids) {
        (lid_closed && CGDisplayIsBuiltin(id) && !is_gone(id) ? result.second : result.first).push_back(id);
      }
      return result;
    }

    /// After turning displays back on: forget the marker, or keep just the offline ones in it.
    void settle_marker(const std::vector<CGDirectDisplayID> &offline) {
      if (offline.empty()) {
        remove_marker();
        return;
      }
      write_marker(offline);
      BOOST_LOG(info) << "Virtual display: the lid is closed, so the built-in display "sv << format_ids(offline) << " comes back on when it opens"sv;
    }

    std::pair<std::size_t, std::size_t> current_pixels(const CGDirectDisplayID id) {
      const CGDisplayModeRef mode = CGDisplayCopyDisplayMode(id);
      if (!mode) {
        return {0, 0};
      }
      const std::pair<std::size_t, std::size_t> pixels {CGDisplayModeGetPixelWidth(mode), CGDisplayModeGetPixelHeight(mode)};
      CGDisplayModeRelease(mode);
      return pixels;
    }

    /**
     * @brief The size of a virtual display for a requested mode, at Sunshine Enhanced's display scale setting.
     * @param width The requested mode's width in pixels.
     * @param height The requested mode's height in pixels.
     * @return The display's size in points and in pixels.
     */
    macos_display_policy::display_size_t scaled_size(const int width, const int height) {
      const int percent = macos_display_policy::scale_percent(config::video.dd.virtual_display_scale_percent, width, height);
      return macos_display_policy::virtual_display_size(width, height, percent);
    }

    macos_display_policy::display_mode_snapshot_t mode_snapshot(const CGDisplayModeRef mode) {
      return {
        .pixel_width = CGDisplayModeGetPixelWidth(mode),
        .pixel_height = CGDisplayModeGetPixelHeight(mode),
        .width = CGDisplayModeGetWidth(mode),
        .height = CGDisplayModeGetHeight(mode),
        .refresh_hz = CGDisplayModeGetRefreshRate(mode),
      };
    }

    bool same_mode(const CGDisplayModeRef a, const CGDisplayModeRef b) {
      return macos_display_policy::same_display_mode(mode_snapshot(a), mode_snapshot(b));
    }

    /**
     * @brief The other (non-Sunshine) displays' modes and HDR states, from before a transition.
     * @details macOS keeps display settings per combination of displays, so adding or removing a
     *          virtual display—or turning a physical display off and back on—can reset scaling,
     *          refresh rate, or High Dynamic Range on external monitors. restore() puts back any
     *          that drifted.
     */
    class saved_modes_t {
    public:
      struct entry_t {
        CGDirectDisplayID id = kCGNullDirectDisplay;
        CGDisplayModeRef mode = nullptr;
        std::optional<bool> hdr_enabled;
      };

      saved_modes_t() {
        for (const auto id : display_list(CGGetActiveDisplayList)) {
          add(id);
        }
      }

      saved_modes_t(const saved_modes_t &) = delete;
      saved_modes_t &operator=(const saved_modes_t &) = delete;

      /// Remember a non-Sunshine display that joined later, unless it's already remembered.
      void add(const CGDirectDisplayID id) {
        if (is_own_display(id) || std::any_of(entries.begin(), entries.end(), [id](const auto &entry) {
              return entry.id == id;
            })) {
          return;
        }
        const CGDisplayModeRef mode = CGDisplayCopyDisplayMode(id);
        const auto hdr = display_hdr_enabled(id);
        if (mode || hdr.has_value()) {
          entries.push_back({id, mode, hdr});
        }
      }

      bool empty() const {
        return entries.empty();
      }

      ~saved_modes_t() {
        for (const auto &entry : entries) {
          if (entry.mode) {
            CGDisplayModeRelease(entry.mode);
          }
        }
      }

      /// Immediately restore any saved display whose mode, refresh rate, or HDR state drifted.
      void apply_restore() const {
        const auto mode_changes = changed_modes();
        if (!mode_changes.empty()) {
          CGDisplayConfigRef config;
          if (CGBeginDisplayConfiguration(&config) == kCGErrorSuccess) {
            for (const auto &[id, mode] : mode_changes) {
              BOOST_LOG(info) << "Virtual display: putting back the mode macOS changed on display "sv << id;
              CGConfigureDisplayWithDisplayMode(config, id, mode, nullptr);
            }
            CGCompleteDisplayConfiguration(config, kCGConfigureForSession);
          }
          // Give WindowServer a moment after mode changes before checking HDR, since switching
          // modes can itself clear HDR on external monitors.
          std::this_thread::sleep_for(250ms);
        }

        const auto hdr_changes = changed_hdr();
        if (!hdr_changes.empty()) {
          for (const auto &[id, want_hdr] : hdr_changes) {
            BOOST_LOG(info) << "Virtual display: restoring HDR ("sv << (want_hdr ? "on"sv : "off"sv)
                            << ") on display "sv << id;
            set_display_hdr_enabled(id, want_hdr);
          }
          wait_until([&hdr_changes]() {
            return std::all_of(hdr_changes.begin(), hdr_changes.end(), [](const auto &item) {
              if (!is_active(item.first)) {
                return true;
              }
              const auto current = display_hdr_enabled(item.first);
              return !macos_display_policy::hdr_state_drifted(item.second, current);
            });
          },
                     1s);
        }
      }

      /// @param wait How long macOS may take to make the change, which it does just after displays change.
      void restore(const std::chrono::milliseconds wait) const {
        if (entries.empty()) {
          return;
        }
        wait_until([this]() {
          return !changed_modes().empty() || !changed_hdr().empty();
        },
                   wait);
        apply_restore();
      }

    private:
      std::vector<std::pair<CGDirectDisplayID, CGDisplayModeRef>> changed_modes() const {
        std::vector<std::pair<CGDirectDisplayID, CGDisplayModeRef>> result;
        for (const auto &entry : entries) {
          if (!entry.mode || !is_active(entry.id)) {
            continue;
          }
          const CGDisplayModeRef current = CGDisplayCopyDisplayMode(entry.id);
          if (current && !same_mode(current, entry.mode)) {
            result.emplace_back(entry.id, entry.mode);
          }
          if (current) {
            CGDisplayModeRelease(current);
          }
        }
        return result;
      }

      std::vector<std::pair<CGDirectDisplayID, bool>> changed_hdr() const {
        std::vector<std::pair<CGDirectDisplayID, bool>> result;
        for (const auto &entry : entries) {
          if (!entry.hdr_enabled.has_value() || !is_active(entry.id)) {
            continue;
          }
          const auto current = display_hdr_enabled(entry.id);
          if (macos_display_policy::hdr_state_drifted(entry.hdr_enabled, current)) {
            result.emplace_back(entry.id, *entry.hdr_enabled);
          }
        }
        return result;
      }

      std::vector<entry_t> entries;
    };

    /// Schedule one non-blocking follow-up check so slow external HDMI/DP link retraining that drops
    /// HDR a second or two after a virtual display joins or leaves still gets restored.
    void schedule_restore_follow_up(std::shared_ptr<saved_modes_t> saved, const std::chrono::milliseconds delay = 2s) {
      if (!saved || saved->empty()) {
        return;
      }
      const auto generation = ++restore_follow_up_generation;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, std::chrono::nanoseconds {delay}.count()), reconcile_queue(), ^{
        if (restore_follow_up_generation.load() != generation) {
          return;
        }
        saved->apply_restore();
        restore_follow_up_done = generation;
      });
    }

    /// The helper that turns displays back on if Sunshine Enhanced exits without doing so.
    using watchdog_t = macos_display_policy::restore_helper_t;

    struct virtual_display_t {
      CGVirtualDisplay *display = nil;
      CGDirectDisplayID id = kCGNullDirectDisplay;
      bool hdr = false;
      int width = 0;  ///< As requested.
      int height = 0;
      double refresh = 0;
      std::size_t mode_width = 0;  ///< Active logical mode width in points.
      std::size_t mode_height = 0;
      std::size_t pixel_width = 0;  ///< As created, which is what gets captured.
      std::size_t pixel_height = 0;
      unsigned int max_pixel_width = 0;  ///< Descriptor backing limit for live scale switches.
      unsigned int max_pixel_height = 0;
      int scale_percent = 0;  ///< Effective UI scale percentage (e.g. 200, 225).
      std::string client_uuid;  ///< Owning paired client UUID, for saved relative edge placement.
      config::video_t::virtual_display_layout_e layout = config::video_t::virtual_display_layout_e::exclusive;  ///< As resolve_layout() gave it.
      bool exclusive = false;  ///< The exclusive layout is in effect: only Sunshine Enhanced's displays stay on.
      std::vector<CGDirectDisplayID> turned_off;  ///< Physical displays to turn back on.
      std::shared_ptr<saved_modes_t> turned_off_modes;  ///< Their modes and HDR states from before.
      macos_display_policy::restore_lock_t restore_lock;
      watchdog_t watchdog;
      /// Bounds how often displays that keep coming back on get turned off again. Opening the lid
      /// can take two: one right away, and one once the changes settle.
      macos_display_policy::attempt_budget_t enforce_budget {6, 60s};
      bool gave_up_enforcing = false;

      virtual_display_t() = default;
      virtual_display_t(const virtual_display_t &) = delete;
      virtual_display_t &operator=(const virtual_display_t &) = delete;
      ~virtual_display_t();
    };

    std::mutex state_mutex;
    std::unique_ptr<virtual_display_t> current;
    int current_users = 0;
    std::atomic<CGDirectDisplayID> current_id {kCGNullDirectDisplay};
    std::atomic<bool> current_hdr {false};
    std::atomic<std::uint64_t> current_scale_generation {0};
    std::atomic<int> current_scale_percent {0};

    watchdog_t start_watchdog(int lock_fd, const std::vector<CGDirectDisplayID> &ids) {
      int fds[2];
      if (pipe(fds) != 0) {
        BOOST_LOG(warning) << "Virtual display: couldn't start the restore helper: "sv << std::strerror(errno);
        return {};
      }
      fcntl(fds[0], F_SETFD, FD_CLOEXEC);
      fcntl(fds[1], F_SETFD, FD_CLOEXEC);
      // If the helper died first, writing "done" must fail rather than raise SIGPIPE here.
      fcntl(fds[1], F_SETNOSIGPIPE, 1);

      char executable[PATH_MAX];
      uint32_t size = sizeof(executable);
      if (_NSGetExecutablePath(executable, &size) != 0) {
        close(fds[0]);
        close(fds[1]);
        BOOST_LOG(warning) << "Virtual display: couldn't start the restore helper: no executable path"sv;
        return {};
      }

      pid_t pid = -1;
      const int result = macos_display_policy::spawn_restore_helper(pid, executable, restore_watchdog_arg, lock_fd, fds[0], ids);
      close(fds[0]);

      if (result != 0) {
        close(fds[1]);
        BOOST_LOG(warning) << "Virtual display: couldn't start the restore helper: "sv << std::strerror(result);
        return {};
      }
      return {pid, fds[1]};
    }

    void stop_watchdog(watchdog_t &watchdog, const bool displays_restored) {
      if (watchdog.fd < 0) {
        watchdog.pid = -1;
        return;
      }
      if (displays_restored) {
        constexpr char done = 'd';
        (void) write(watchdog.fd, &done, 1);
      }
      // Without "done", the helper turns the displays back on itself.
      close(watchdog.fd);
      watchdog.fd = -1;
      const pid_t pid = watchdog.pid;
      watchdog.pid = -1;
      if (!wait_until([pid]() {
            return waitpid(pid, nullptr, WNOHANG) != 0;
          },
                      3s)) {
        // Still waiting for a slow monitor to come on: reap it once it's done, so it doesn't stay a zombie.
        std::thread([pid]() {
          while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
          }
        }).detach();
      }
    }

    // Close our duplicate before signaling EOF. Otherwise even a sleeping
    // helper would keep the next session out through our copy of the lock.
    bool hand_off_restore(macos_display_policy::restore_lock_t &lock, watchdog_t &helper, const std::vector<CGDirectDisplayID> &ids) {
      if (!helper.running()) helper = start_watchdog(lock.fd(), ids);
      if (!helper.running()) return false;
      lock.release();
      stop_watchdog(helper, false);
      return true;
    }

    /// The safeguards and display changes macos_display_policy::cover_and_turn_off() makes.
    macos_display_policy::safeguard_ops_t safeguard_ops(const virtual_display_t &display) {
      return {
        .write_marker = write_marker,
        .remove_marker = remove_marker,
        .start_helper = [fd = display.restore_lock.fd()](const auto &ids) {
          return start_watchdog(fd, ids);
        },
        .stop_helper = stop_watchdog,
        .turn_off = [](const std::vector<CGDirectDisplayID> &ids) {
          return ids.empty() || set_displays_enabled(ids, false);
        },
      };
    }

    /// The displays the exclusive layout keeps on, and whether a Remote Monitor is still being made.
    std::pair<std::vector<CGDirectDisplayID>, bool> exclusive_keep_on(const CGDirectDisplayID stream_display, const std::vector<CGDirectDisplayID> &candidates);

    bool turn_off_other_displays(virtual_display_t &display, std::shared_ptr<saved_modes_t> pre_create_modes = nullptr) {
      if (!configure_display_enabled()) {
        return false;
      }

      // Never change displays or replace the marker while an earlier helper is
      // still restoring. If it stalls, fall back to non-exclusive streaming.
      const auto path = marker_path().string() + ".lock";
      if (!wait_until([&] { return display.restore_lock.try_acquire(path); }, 22s)) {
        return false;
      }
      // A failed restore can leave displays absent from the online list. Adopt
      // those displays (including a closed lid) even if nothing new needs disabling.
      const auto previous = read_marker();
      const auto online = display_list(CGGetOnlineDisplayList);
      const auto [keep_on, pending] = exclusive_keep_on(display.id, online);
      const auto plan = macos_display_policy::plan_exclusive_layout(online, keep_on, previous, pending);
      auto others = previous;
      others.insert(others.end(), plan.newly_tracked.begin(), plan.newly_tracked.end());
      if (others.empty()) {
        // Such as a MacBook with its lid closed, or while a Remote Monitor is still being made:
        // displays that come on later are turned off then.
        display.exclusive = true;
        return true;
      }

      // Safeguards first: macOS won't turn these back on if Sunshine Enhanced dies.
      // Reuse the pre-create snapshot so physical displays' original modes and HDR states were
      // recorded before the virtual display disturbed WindowServer's display set.
      display.turned_off_modes = pre_create_modes ? std::move(pre_create_modes) : std::make_shared<saved_modes_t>();
      for (const auto id : others) {
        display.turned_off_modes->add(id);
      }
      if (macos_display_policy::cover_and_turn_off(safeguard_ops(display), display.watchdog, previous, others, plan.turn_off) != macos_display_policy::cover_result_e::turned_off) {
        if (previous.empty()) {
          display.restore_lock.release();
        } else if (!hand_off_restore(display.restore_lock, display.watchdog, previous)) {
          // No child could start. Retain responsibility through teardown.
          display.turned_off = previous;
        }
        return false;
      }
      display.exclusive = true;
      display.turned_off = std::move(others);
      // Let the desktop settle before capture starts: a capture set up while displays are still
      // going away can get no frames at all.
      wait_until([&display]() {
        return CGDisplayIsMain(display.id) && std::none_of(display.turned_off.begin(), display.turned_off.end(), is_active);
      },
                 5s);
      return true;
    }

    void make_main(const CGDirectDisplayID id) {
      // The display at (0, 0) is the main one; keep the others to its right in their current order.
      const auto others = display_list(CGGetActiveDisplayList);
      double min_x = 0;
      for (const auto other : others) {
        if (other != id) {
          min_x = std::min(min_x, CGDisplayBounds(other).origin.x);
        }
      }
      const double shift = CGDisplayBounds(id).size.width - min_x;

      CGDisplayConfigRef config;
      if (CGBeginDisplayConfiguration(&config) != kCGErrorSuccess) {
        return;
      }
      CGConfigureDisplayOrigin(config, id, 0, 0);
      for (const auto other : others) {
        if (other != id) {
          const CGRect bounds = CGDisplayBounds(other);
          CGConfigureDisplayOrigin(config, other, static_cast<int32_t>(bounds.origin.x + shift), static_cast<int32_t>(bounds.origin.y));
        }
      }
      CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly);
    }

    /// Whether macOS decides where a layout puts the virtual display, and so where the user moves it is remembered.
    bool placement_remembered(const config::video_t::virtual_display_layout_e layout) {
      // macOS keeps displays adjacent, so the isolated layout behaves like the plain one.
      return layout == config::video_t::virtual_display_layout_e::extended || layout == config::video_t::virtual_display_layout_e::extended_isolated;
    }

    std::filesystem::path positions_path() {
      return platf::appdata() / "macos_virtual_display_positions";
    }

    /// A physical display's identity, which stays the same across reconnections and restarts.
    std::string display_identity(const CGDirectDisplayID id) {
      std::ostringstream identity;
      identity << std::hex << CGDisplayVendorNumber(id) << '-' << CGDisplayModelNumber(id) << '-' << CGDisplaySerialNumber(id);
      return identity.str();
    }

    /// The physical display the virtual display's position is kept against: the main one, or else the first that's on.
    std::optional<CGDirectDisplayID> position_anchor(const CGDirectDisplayID virtual_display) {
      const auto main = CGMainDisplayID();
      if (main != virtual_display && !is_own_display(main)) {
        return main;
      }
      for (const auto id : display_list(CGGetActiveDisplayList)) {
        if (id != virtual_display && !is_own_display(id)) {
          return id;
        }
      }
      return std::nullopt;
    }

    std::vector<macos_display_policy::placed_display_t> arrangement() {
      std::vector<macos_display_policy::placed_display_t> displays;
      for (const auto id : display_list(CGGetActiveDisplayList)) {
        const auto origin = CGDisplayBounds(id).origin;
        displays.push_back({id, {static_cast<int>(std::lround(origin.x)), static_cast<int>(std::lround(origin.y))}});
      }
      return displays;
    }

    std::vector<macos_display_policy::remembered_position_t> read_positions() {
      std::ifstream file {positions_path()};
      const std::string text {std::istreambuf_iterator<char> {file}, std::istreambuf_iterator<char> {}};
      return macos_display_policy::parse_positions(text);
    }

    /// Put the virtual display back where the user last put it beside the physical display that's on now.
    void restore_position(const virtual_display_t &display) {
      const auto anchor = position_anchor(display.id);
      if (!anchor) {
        return;
      }
      const auto position = macos_display_policy::position_against(read_positions(), display_identity(*anchor));
      if (!position) {
        return;
      }
      const auto moves = macos_display_policy::moves_to_position(arrangement(), display.id, *anchor, *position);
      if (moves.empty()) {
        return;
      }
      CGDisplayConfigRef config;
      if (CGBeginDisplayConfiguration(&config) != kCGErrorSuccess) {
        return;
      }
      for (const auto &move : moves) {
        CGConfigureDisplayOrigin(config, move.id, move.origin.x, move.origin.y);
      }
      if (CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly) == kCGErrorSuccess) {
        BOOST_LOG(info) << "Virtual display: put back where it was, "sv << position->offset.x << ", "sv << position->offset.y << " from display "sv << *anchor
                        << (position->main ? ", as the main display"sv : ""sv);
      }
    }

    /// Remember where the virtual display is now, against the physical display beside it.
    void record_position(const virtual_display_t &display) {
      const auto anchor = position_anchor(display.id);
      if (!anchor || !is_active(display.id)) {
        return;
      }
      const auto position = macos_display_policy::observe_position(arrangement(), display.id, *anchor, display_identity(*anchor));
      auto positions = read_positions();
      if (!position || !macos_display_policy::remember_position(positions, *position)) {
        return;
      }
      if (write_atomically(positions_path(), macos_display_policy::format_positions(positions))) {
        BOOST_LOG(info) << "Virtual display: remembering where it was moved, "sv << position->offset.x << ", "sv << position->offset.y << " from display "sv << *anchor
                        << (position->main ? ", as the main display"sv : ""sv);
      }
    }

    /// Place an extended virtual display using the client's saved relative edge in `remote_display_topology`.
    bool apply_saved_placement_locked(const virtual_display_t &display) {
      if (display.client_uuid.empty() || !is_active(display.id)) {
        return false;
      }
      auto baseline = remote_baseline();
      std::vector<remote_display_topology::node_t> active_physical;
      const auto self_id = std::to_string(display.id);
      for (auto &node : baseline) {
        if (node.physical && node.id != self_id) {
          active_physical.push_back(std::move(node));
        }
      }
      if (active_physical.empty()) {
        return false;
      }

      remote_display_topology::node_t target;
      target.id = display.client_uuid;
      target.active = true;
      target.layout_width = static_cast<int>(display.mode_width);
      target.layout_height = static_cast<int>(display.mode_height);
      target.configured_mode = {
        .width = static_cast<int>(display.pixel_width),
        .height = static_cast<int>(display.pixel_height),
        .refresh_hz = static_cast<int>(std::lround(display.refresh > 0 ? display.refresh : 60.0)),
        .hdr = display.hdr,
      };

      const auto saved = remote_display_topology::instance().saved_stream_placement(target, active_physical);
      if (!saved.position) {
        return false;
      }

      CGDisplayConfigRef config;
      if (CGBeginDisplayConfiguration(&config) != kCGErrorSuccess) {
        return false;
      }
      CGConfigureDisplayOrigin(config, display.id, saved.position->x, saved.position->y);
      if (CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly) != kCGErrorSuccess) {
        return false;
      }
      BOOST_LOG(info) << "Virtual display: placed at "sv << saved.position->x << ", "sv << saved.position->y
                      << " from saved layout for client "sv << display.client_uuid;
      return true;
    }

    void apply_layout(virtual_display_t &display, std::shared_ptr<saved_modes_t> pre_create_modes = nullptr) {
      using layout_e = config::video_t::virtual_display_layout_e;
      const auto layout = display.layout;

      if (layout == layout_e::exclusive) {
        if (turn_off_other_displays(display, std::move(pre_create_modes))) {
          return;
        }
        BOOST_LOG(warning) << "Virtual display: couldn't turn off the other displays; making it the main display instead"sv;
      }
      if (placement_remembered(layout)) {
        if (!apply_saved_placement_locked(display)) {
          restore_position(display);
        }
        return;
      }
      make_main(display.id);
    }

    // With HiDPI, macOS defaults to the standard-density variant of the mode, so pick the exact pixel
    // (and optional logical point) size.
    void select_mode(const CGDirectDisplayID id, const size_t pixel_width, const size_t pixel_height,
                     const size_t mode_width = 0, const size_t mode_height = 0) {
      NSDictionary *options = @{(__bridge NSString *) kCGDisplayShowDuplicateLowResolutionModes: @YES};
      CGDisplayModeRef chosen = nullptr;
      wait_until([&]() {
        const CFArrayRef modes = CGDisplayCopyAllDisplayModes(id, (__bridge CFDictionaryRef) options);
        if (!modes) {
          return false;
        }
        for (CFIndex i = 0; i < CFArrayGetCount(modes) && !chosen; ++i) {
          const auto mode = (CGDisplayModeRef) CFArrayGetValueAtIndex(modes, i);
          const bool pixels_match = CGDisplayModeGetPixelWidth(mode) == pixel_width && CGDisplayModeGetPixelHeight(mode) == pixel_height;
          const bool points_match = (mode_width == 0 && mode_height == 0) ||
                                    (CGDisplayModeGetWidth(mode) == mode_width && CGDisplayModeGetHeight(mode) == mode_height);
          if (pixels_match && points_match) {
            chosen = CGDisplayModeRetain(mode);
          }
        }
        CFRelease(modes);
        return chosen != nullptr;
      },
                 3s);

      if (!chosen) {
        BOOST_LOG(warning) << "Virtual display: no "sv << pixel_width << 'x' << pixel_height << " mode; using macOS's default"sv;
        return;
      }
      CGDisplayConfigRef config;
      if (CGBeginDisplayConfiguration(&config) == kCGErrorSuccess) {
        CGConfigureDisplayWithDisplayMode(config, id, chosen, nullptr);
        CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly);
      }
      CGDisplayModeRelease(chosen);
    }

    /**
     * @brief Create a virtual display, bring it online, and pick its mode, without arranging it.
     * @param name Shown in System Settings > Displays.
     * @param serial Distinguishes the display from Sunshine Enhanced's others, so macOS remembers each one's settings.
     *               If macOS still has a display with it, the display can get another.
     * @param hdr Make it an HDR display, where this macOS can.
     */
    std::unique_ptr<virtual_display_t> make_display(NSString *name, const unsigned int serial, const int width, const int height, const double refresh, const bool hdr, const bool restore_other_displays = true) {
      const Class descriptor_class = NSClassFromString(@"CGVirtualDisplayDescriptor");
      const Class display_class = NSClassFromString(@"CGVirtualDisplay");
      const Class settings_class = NSClassFromString(@"CGVirtualDisplaySettings");
      const Class mode_class = NSClassFromString(@"CGVirtualDisplayMode");
      if (!descriptor_class || !display_class || !settings_class || !mode_class) {
        BOOST_LOG(warning) << "Virtual display: not supported by this macOS"sv;
        return nullptr;
      }

      const bool make_hdr = hdr && can_make_hdr();
      if (hdr && !make_hdr) {
        BOOST_LOG(info) << "Virtual display: this macOS can't make it HDR, so the stream is SDR"sv;
      }

      // During a dark wake no display comes online, virtual ones included.
      platf::wake_displays();
      auto other_modes = restore_other_displays ? std::make_shared<saved_modes_t>() : nullptr;

      // HiDPI modes are sized in points; their backing store, which is what gets captured, is 2x.
      // At a scale other than 200% that differs from the stream's size, and the capture scales it.
      const auto size = scaled_size(width, height);
      const bool hidpi = size.hidpi;
      const unsigned int mode_width = size.width;
      const unsigned int mode_height = size.height;
      const unsigned int pixel_width = size.pixel_width;
      const unsigned int pixel_height = size.pixel_height;

      const unsigned int max_pixels_wide = std::max<unsigned int>(pixel_width, std::min<unsigned int>(static_cast<unsigned int>(std::max(width, 1)) * 2, 7680));
      const unsigned int max_pixels_high = std::max<unsigned int>(pixel_height, std::min<unsigned int>(static_cast<unsigned int>(std::max(height, 1)) * 2, 4320));
      CGVirtualDisplayDescriptor *descriptor = [[descriptor_class alloc] init];
      descriptor.queue = dispatch_queue_create("io.github.Dey410.sunshine-enhanced.virtual-display", DISPATCH_QUEUE_SERIAL);
      descriptor.name = name;
      descriptor.maxPixelsWide = max_pixels_wide;
      descriptor.maxPixelsHigh = max_pixels_high;
      // Only informs macOS's defaults: a Retina or a standard pixel density to match the mode.
      const double ppi = hidpi ? 220.0 : 110.0;
      descriptor.sizeInMillimeters = CGSizeMake(pixel_width / ppi * 25.4, pixel_height / ppi * 25.4);
      descriptor.vendorID = vendor_id;
      descriptor.productID = product_id;
      descriptor.serialNum = serial;
      if (make_hdr) {
        // A wide gamut, as on Apple's HDR displays: Display P3 primaries and a D65 white point.
        descriptor.redPrimary = CGPointMake(0.680, 0.320);
        descriptor.greenPrimary = CGPointMake(0.265, 0.690);
        descriptor.bluePrimary = CGPointMake(0.150, 0.060);
        descriptor.whitePoint = CGPointMake(0.3127, 0.3290);
      }
      descriptor.terminationHandler = ^(id, id) {
        BOOST_LOG(warning) << "Virtual display: macOS removed the virtual display"sv;
      };

      auto result = std::make_unique<virtual_display_t>();
      macos_display_policy::serial_ops_t ops;
      ops.make = [&](const std::uint32_t candidate) {
        descriptor.serialNum = candidate;
        result->display = [[display_class alloc] initWithDescriptor:descriptor];
        return result->display != nil;
      };
      ops.serials_in_use = own_serials;
      ops.wake = [serial]() {
        BOOST_LOG(warning) << "Virtual display: macOS still has an earlier one with serial "sv << serial << ", as after a dark wake; waking the Mac so it removes it"sv;
        platf::wake_displays();
      };
      ops.wait = [](const std::function<bool()> &done) {
        return wait_until(done, 5s);
      };
      const auto made = macos_display_policy::make_with_free_serial(serial, ops);
      if (!made) {
        BOOST_LOG(error) << "Virtual display: macOS refused to create it"sv;
        return nullptr;
      }
      if (*made != serial) {
        BOOST_LOG(warning) << "Virtual display: the earlier one stayed, so this one has serial "sv << *made << ", and macOS treats it as a new display"sv;
      }

      CGVirtualDisplaySettings *settings = [[settings_class alloc] init];
      settings.hiDPI = hidpi ? 1 : 0;
      CGVirtualDisplayMode *mode = make_hdr ?
                                     [[mode_class alloc] initWithWidth:mode_width height:mode_height refreshRate:refresh transferFunction:hdr_transfer_function] :
                                     [[mode_class alloc] initWithWidth:mode_width height:mode_height refreshRate:refresh];
      settings.modes = @[mode];
      if (![result->display applySettings:settings]) {
        BOOST_LOG(error) << "Virtual display: macOS rejected "sv << mode_width << 'x' << mode_height << '@' << refresh << "Hz"sv;
        return nullptr;
      }
      result->id = result->display.displayID;
      result->hdr = make_hdr;
      result->mode_width = mode_width;
      result->mode_height = mode_height;
      result->max_pixel_width = max_pixels_wide;
      result->max_pixel_height = max_pixels_high;

      if (!wait_until([id = result->id]() {
            return is_active(id);
          },
                      5s)) {
        BOOST_LOG(error) << "Virtual display: it never came online"sv;
        return nullptr;
      }

      if (hidpi) {
        select_mode(result->id, pixel_width, pixel_height, mode_width, mode_height);
      }
      std::tie(result->pixel_width, result->pixel_height) = current_pixels(result->id);
      if (other_modes) {
        other_modes->restore(1s);
        schedule_restore_follow_up(other_modes);
      }
      BOOST_LOG(info) << "Virtual display: "sv << name.UTF8String << ' ' << pixel_width << 'x' << pixel_height << '@' << refresh << "Hz"sv
                      << (make_hdr ? " HDR"sv : ""sv)
                      << (hidpi ? " (Retina, looks like "s + std::to_string(mode_width) + 'x' + std::to_string(mode_height) + ')' : ""s)
                      << (std::cmp_not_equal(pixel_width, width) || std::cmp_not_equal(pixel_height, height) ? ", scaled to "s + std::to_string(width) + 'x' + std::to_string(height) : ""s)
                      << ", display id "sv << result->id;
      return result;
    }

    std::unique_ptr<virtual_display_t> create(
      const video::config_t &config,
      const config::video_t::virtual_display_layout_e layout,
      const std::string &client_uuid) {
      const double refresh = config.framerateX100 > 0 ? config.framerateX100 / 100.0 : config.framerate;
      const bool hdr = config.dynamicRange > 0 && !config.prefer_sdr_10bit && !config.force_sdr;
      // Wake displays and snapshot physical modes + HDR before creating the virtual display, so
      // both Extended layout restoration and Exclusive layout turn-back-on hold the pristine state.
      platf::wake_displays();
      auto pre_create_modes = std::make_shared<saved_modes_t>();
      auto result = make_display(@PROJECT_NAME, serial_number, config.width, config.height, refresh, hdr, /*restore_other_displays=*/false);
      if (!result) {
        pre_create_modes->restore(500ms);
        BOOST_LOG(warning) << "Virtual display: streaming the physical display instead"sv;
        return nullptr;
      }
      result->width = config.width;
      result->height = config.height;
      result->refresh = refresh;
      result->scale_percent = macos_display_policy::scale_percent(
        config::video.dd.virtual_display_scale_percent,
        config.width,
        config.height
      );
      result->client_uuid = client_uuid;
      result->layout = layout;
      apply_layout(*result, pre_create_modes);
      if (!result->turned_off.empty()) {
        BOOST_LOG(info) << "Virtual display: physical displays turned off"sv;
      } else {
        pre_create_modes->restore(1s);
        schedule_restore_follow_up(pre_create_modes);
      }
      return result;
    }

    // ARC keeps the last usable display alive while the helper retries. Never
    // block the stream mutex on a stuck monitor, or issue changes from here.
    void hold_until_awake(CGVirtualDisplay *screen, std::vector<CGDirectDisplayID> ids) {
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), reconcile_queue(), ^{
        if (current_id.load() != kCGNullDirectDisplay) {
          awaiting_wake = false;
          return;  // A new virtual display has taken over.
        }
        const auto online = split_offline(ids).first;
        if (std::any_of(online.begin(), online.end(), [](auto id) {
              return !is_gone(id) && (!is_active(id) || CGDisplayIsAsleep(id));
            })) {
          hold_until_awake(screen, ids);
        } else {
          awaiting_wake = false;
        }
      });
    }

    virtual_display_t::~virtual_display_t() {
      ++removals_in_progress;
      auto removal_done = util::fail_guard([]() {
        --removals_in_progress;
      });
      auto other_modes = std::make_shared<saved_modes_t>();
      bool restored = true;
      if (!turned_off.empty()) {
        // A stream can end while the Mac is half-awake, where displays never come back online.
        platf::wake_displays();
        const auto [online, offline] = split_offline(turned_off);
        restored = turn_on(online);
        if (restored) {
          settle_marker(offline);
          BOOST_LOG(info) << "Virtual display: physical displays turned back on"sv;
        } else {
          BOOST_LOG(error) << "Virtual display: physical displays "sv << format_ids(online)
                           << " still off or asleep; the restore helper will retry"sv;
        }
      }
      if (restored) {
        stop_watchdog(watchdog, true);
      } else if (!hand_off_restore(restore_lock, watchdog, turned_off)) {
        BOOST_LOG(error) << "Virtual display: no restore helper available; keeping the marker"sv;
      }

      if (!restored) {
        awaiting_wake = true;
        hold_until_awake(display, turned_off);
      }
      display = nil;
      if (restored && id != kCGNullDirectDisplay) {
        wait_until([id = id]() {
          return !is_active(id);
        },
                   3s);
      }
      if (turned_off_modes) {
        turned_off_modes->restore(1500ms);
        schedule_restore_follow_up(turned_off_modes);
      }
      if (!other_modes->empty()) {
        other_modes->restore(1000ms);
        if (!turned_off_modes) {
          schedule_restore_follow_up(other_modes);
        }
      }
    }

    void release() {
      std::lock_guard lock {state_mutex};
      if (--current_users > 0) {
        return;
      }
      current_id = kCGNullDirectDisplay;
      current_hdr = false;
      current_scale_percent.store(0, std::memory_order_release);
      current.reset();
    }
  }  // namespace

  namespace {
    std::mutex pause_hold_mutex;
    std::shared_ptr<void> pause_hold;
    std::uint64_t pause_hold_generation = 0;

    // A paused game's display can only be reused by a stream that wants the same mode and layout.
    bool pause_hold_is_stale(const video::config_t &config, const config::video_t::virtual_display_layout_e layout) {
      {
        std::lock_guard lock {pause_hold_mutex};
        if (!pause_hold) {
          return false;
        }
      }
      const double refresh = config.framerateX100 > 0 ? config.framerateX100 / 100.0 : config.framerate;
      const bool hdr = config.dynamicRange > 0 && !config.prefer_sdr_10bit && !config.force_sdr;
      std::lock_guard lock {state_mutex};
      return current && current_users == 1 &&
             (current->width != config.width || current->height != config.height || current->refresh != refresh || current->hdr != hdr || current->layout != layout);
    }
  }  // namespace

  void end_pause_hold() {
    std::shared_ptr<void> held;  // released outside the lock: releasing can take seconds
    {
      std::lock_guard lock {pause_hold_mutex};
      held = std::move(pause_hold);
      ++pause_hold_generation;
    }
  }

  std::string classify_connection_path(const std::string &client_address, const bool usb) {
    namespace path = macos_connection_path;
    if (usb) {
      return std::string {path::key(path::path_e::usb)};
    }
    const auto routes = path::read_routes(native_host::routing_table(std::chrono::seconds(1)));
    const auto how = path::classify(client_address, false, routes);
    return std::string {path::key(how)};
  }

  resolved_layout_t resolve_layout_details(const config::video_t::virtual_display_layout_e requested, const std::string &client_address, const bool usb) {
    using layout_e = config::video_t::virtual_display_layout_e;
    namespace path = macos_connection_path;

    if (usb) {
      const auto resolved = requested == layout_e::automatic ? layout_e::extended : requested;
      if (requested == layout_e::automatic) {
        BOOST_LOG(info) << "Virtual display: the client at "sv << client_address << " connected "sv << path::describe(path::path_e::usb)
                        << ", so its display extends the desktop"sv;
      }
      return {resolved, std::string {path::key(path::path_e::usb)}};
    }

    // As the native app's service, only the app sees the neighbors' hardware addresses; ask it first.
    const auto routes = path::read_routes(native_host::routing_table(std::chrono::seconds(1)));
    const auto how = path::classify(client_address, false, routes);
    const std::string path_key {path::key(how)};
    if (requested != layout_e::automatic) {
      return {requested, path_key};
    }
    if (how == path::path_e::beyond_network && !path::hardware_addresses_visible(routes)) {
      BOOST_LOG(warning) << "Virtual display: macOS hides this Mac's network neighbors from Sunshine Enhanced, so Automatic can't tell a client at home from one away. "sv
                         << "Allow Sunshine Enhanced in System Settings > Privacy & Security > Local Network"sv;
    }
    const bool direct = path::is_direct(how);
    BOOST_LOG(info) << "Virtual display: the client at "sv << client_address << " connected "sv << path::describe(how)
                    << (direct ? ", so its display extends the desktop"sv : ", so its display replaces the others"sv);
    return {direct ? layout_e::extended : layout_e::exclusive, path_key};
  }

  config::video_t::virtual_display_layout_e resolve_layout(const config::video_t::virtual_display_layout_e requested, const std::string &client_address, const bool usb) {
    return resolve_layout_details(requested, client_address, usb).layout;
  }

  std::shared_ptr<void> acquire(const video::config_t &config, const config::video_t::virtual_display_layout_e layout, const std::string &client_uuid, const std::optional<bool> wanted) {
    if (!wanted.value_or(config::video.virtual_display_mode != config::video_t::virtual_display_mode_e::disabled)) {
      // A paused game's display would keep the physical displays off, or in second place.
      if (wanted) {
        end_pause_hold();
      }
      return nullptr;
    }

    if (pause_hold_is_stale(config, layout)) {
      end_pause_hold();
    }

    std::lock_guard lock {state_mutex};
    if (!current) {
      current = create(config, layout, client_uuid);
      if (!current) {
        return nullptr;
      }
      current_hdr = current->hdr;
      current_id = current->id;
      current_scale_percent.store(current->scale_percent, std::memory_order_release);
    } else if (current->client_uuid.empty() && !client_uuid.empty()) {
      current->client_uuid = client_uuid;
      if (!current->exclusive && placement_remembered(current->layout)) {
        (void) apply_saved_placement_locked(*current);
      }
    }
    ++current_users;

    static int token;
    return std::shared_ptr<void>(&token, [](void *) {
      release();
    });
  }

  namespace {
    std::mutex launch_hold_mutex;
    std::shared_ptr<void> launch_hold;
    std::uint64_t launch_hold_generation = 0;
  }  // namespace

  void hold_for_launch(const video::config_t &config, const config::video_t::virtual_display_layout_e layout, const std::string &client_uuid, const std::optional<bool> wanted) {
    auto held = acquire(config, layout, client_uuid, wanted);
    if (!held) {
      return;
    }

    std::shared_ptr<void> previous;  // released outside the lock: releasing can take seconds
    std::uint64_t generation;
    {
      std::lock_guard lock {launch_hold_mutex};
      previous = std::exchange(launch_hold, std::move(held));
      generation = ++launch_hold_generation;
    }

    std::thread([generation]() {
      std::this_thread::sleep_for(30s);
      std::shared_ptr<void> expired;
      {
        std::lock_guard lock {launch_hold_mutex};
        if (launch_hold_generation == generation) {
          expired = std::move(launch_hold);
        }
      }
      if (expired) {
        BOOST_LOG(info) << "Virtual display: no stream started within 30 seconds of the launch; removing it"sv;
      }
    }).detach();
  }

  void hold_for_pause(const std::chrono::seconds timeout) {
    std::shared_ptr<void> held;
    {
      std::lock_guard lock {state_mutex};
      if (!current) {
        return;
      }
      ++current_users;
      static int token;
      held = std::shared_ptr<void>(&token, [](void *) {
        release();
      });
    }

    std::shared_ptr<void> previous;  // released outside the lock: releasing can take seconds
    std::uint64_t generation;
    {
      std::lock_guard lock {pause_hold_mutex};
      previous = std::exchange(pause_hold, std::move(held));
      generation = ++pause_hold_generation;
    }
    BOOST_LOG(info) << "Virtual display: keeping it while the session is paused"sv;

    if (timeout.count() > 0) {
      std::thread([generation, timeout]() {
        std::this_thread::sleep_for(timeout);
        std::shared_ptr<void> expired;
        {
          std::lock_guard lock {pause_hold_mutex};
          if (pause_hold_generation == generation) {
            expired = std::move(pause_hold);
          }
        }
        if (expired) {
          BOOST_LOG(info) << "Virtual display: paused session timed out; removing it"sv;
        }
      }).detach();
    }
  }

  void end_launch_hold() {
    std::shared_ptr<void> held;
    {
      std::lock_guard lock {launch_hold_mutex};
      held = std::move(launch_hold);
      ++launch_hold_generation;
    }
  }

  std::optional<std::uint32_t> active_display_id() {
    const auto id = current_id.load();
    return id == kCGNullDirectDisplay ? std::nullopt : std::optional<std::uint32_t> {id};
  }

  std::uint64_t scale_generation() {
    return current_scale_generation.load(std::memory_order_acquire);
  }

  int active_scale_percent() {
    return current_scale_percent.load(std::memory_order_acquire);
  }

  bool apply_saved_placement() {
    std::lock_guard lock {state_mutex};
    if (!current || current->exclusive || !placement_remembered(current->layout)) {
      return false;
    }
    return apply_saved_placement_locked(*current);
  }

  bool apply_scale_percent(const int configured_percent) {
    @autoreleasepool {
      const Class settings_class = NSClassFromString(@"CGVirtualDisplaySettings");
      const Class mode_class = NSClassFromString(@"CGVirtualDisplayMode");
      if (!settings_class || !mode_class) {
        return false;
      }

      std::lock_guard lock {state_mutex};
      if (!current || current->display == nil || current->id == kCGNullDirectDisplay || current->width <= 0 || current->height <= 0) {
        return false;
      }

      const int percent = macos_display_policy::scale_percent(configured_percent, current->width, current->height);
      const auto size = macos_display_policy::virtual_display_size(current->width, current->height, percent);
      if (size.width == current->mode_width && size.height == current->mode_height &&
          size.pixel_width == current->pixel_width && size.pixel_height == current->pixel_height) {
        return true;
      }
      if (current->max_pixel_width > 0 && current->max_pixel_height > 0 &&
          (size.pixel_width > current->max_pixel_width || size.pixel_height > current->max_pixel_height)) {
        BOOST_LOG(warning) << "Virtual display: live scale "sv << percent << "% requires "sv << size.pixel_width << 'x' << size.pixel_height
                           << " which exceeds descriptor limit "sv << current->max_pixel_width << 'x' << current->max_pixel_height;
        return false;
      }

      auto other_modes = std::make_shared<saved_modes_t>();
      CGVirtualDisplaySettings *settings = [[settings_class alloc] init];
      settings.hiDPI = size.hidpi ? 1 : 0;
      CGVirtualDisplayMode *mode = current->hdr ?
                                     [[mode_class alloc] initWithWidth:size.width height:size.height refreshRate:current->refresh transferFunction:hdr_transfer_function] :
                                     [[mode_class alloc] initWithWidth:size.width height:size.height refreshRate:current->refresh];
      settings.modes = @[mode];
      if (![current->display applySettings:settings]) {
        BOOST_LOG(warning) << "Virtual display: macOS rejected live scale "sv << percent << "% ("sv << size.width << 'x' << size.height << '@' << current->refresh << "Hz)"sv;
        return false;
      }

      select_mode(current->id, size.pixel_width, size.pixel_height, size.width, size.height);
      current->mode_width = size.width;
      current->mode_height = size.height;
      current->scale_percent = percent;
      std::tie(current->pixel_width, current->pixel_height) = current_pixels(current->id);
      other_modes->restore(500ms);
      schedule_restore_follow_up(other_modes);
      current_scale_percent.store(percent, std::memory_order_release);
      current_scale_generation.fetch_add(1, std::memory_order_acq_rel);

      BOOST_LOG(info) << "Virtual display: updated live UI scale to "sv << percent << "% ("sv
                      << current->pixel_width << 'x' << current->pixel_height
                      << (size.hidpi ? ", Retina looks like "s + std::to_string(size.width) + 'x' + std::to_string(size.height) : ", 1x"s)
                      << "), display id "sv << current->id;
      return true;
    }
  }

  namespace {
    struct remote_display_t {
      std::unique_ptr<virtual_display_t> display;
      remote_display_topology::mode_t mode;  ///< As requested.
    };

    void request_exclusive_enforcement();

    std::mutex remote_mutex;  ///< Held while displays are created, which takes seconds.
    std::map<std::string, remote_display_t> remote_displays;  ///< By client UUID.

    // The displays' IDs, for lookups from input and capture that mustn't wait on remote_mutex.
    std::mutex remote_ids_mutex;
    std::vector<CGDirectDisplayID> remote_ids;
    std::vector<CGDirectDisplayID> remote_hdr_ids;
    int remote_displays_pending = 0;  ///< Remote Monitor displays being made, not yet in remote_ids.

    // Call with remote_mutex held.
    void publish_remote_ids() {
      std::vector<CGDirectDisplayID> ids;
      std::vector<CGDirectDisplayID> hdr_ids;
      for (const auto &[_, remote] : remote_displays) {
        if (remote.display) {
          ids.push_back(remote.display->id);
          if (remote.display->hdr) {
            hdr_ids.push_back(remote.display->id);
          }
        }
      }
      std::lock_guard lock {remote_ids_mutex};
      remote_ids = std::move(ids);
      remote_hdr_ids = std::move(hdr_ids);
    }

    // A serial per client (FNV-1a of its UUID), so macOS remembers each Remote Monitor's settings.
    unsigned int remote_serial(const std::string &client_uuid) {
      std::uint32_t hash = 2166136261u;
      for (const unsigned char c : client_uuid) {
        hash = (hash ^ c) * 16777619u;
      }
      return hash == serial_number ? hash + 1 : hash;
    }

    int current_refresh_hz(const CGDirectDisplayID id) {
      const CGDisplayModeRef mode = CGDisplayCopyDisplayMode(id);
      const double refresh = mode ? CGDisplayModeGetRefreshRate(mode) : 0;
      if (mode) {
        CGDisplayModeRelease(mode);
      }
      // Built-in and virtual displays can report 0.
      return refresh > 0 ? static_cast<int>(std::lround(refresh)) : 60;
    }

    std::string display_label(const CGDirectDisplayID id) {
      for (NSScreen *screen in NSScreen.screens) {
        NSNumber *number = screen.deviceDescription[@"NSScreenNumber"];
        if (number.unsignedIntValue == id) {
          return screen.localizedName.UTF8String;
        }
      }
      return "Display "s + std::to_string(id);
    }
  }  // namespace

  bool remote_create_or_reclaim(const std::string &client_uuid, const std::string &client_label, const remote_display_topology::mode_t &mode) {
    std::lock_guard lock {remote_mutex};
    auto &remote = remote_displays[client_uuid];
    if (remote.display && is_active(remote.display->id) && remote.mode.width == mode.width && remote.mode.height == mode.height && remote.mode.refresh_hz == mode.refresh_hz && remote.mode.hdr == mode.hdr) {
      return true;
    }

    // Until it's published, the exclusive layout leaves displays it hasn't seen before alone: the
    // new display could be taken for a physical one. Once it is, the layout is enforced again.
    {
      std::lock_guard ids_lock {remote_ids_mutex};
      ++remote_displays_pending;
    }
    const auto published = util::fail_guard([]() {
      {
        std::lock_guard ids_lock {remote_ids_mutex};
        --remote_displays_pending;
      }
      request_exclusive_enforcement();
    });

    // A new mode gets a new display: two at once with the same serial would confuse macOS.
    remote.display.reset();
    publish_remote_ids();
    NSString *name = client_label.empty() ? @PROJECT_NAME " Remote Monitor" : @(client_label.c_str());
    remote.display = make_display(name, remote_serial(client_uuid), mode.width, mode.height, mode.refresh_hz, mode.hdr);
    if (!remote.display) {
      remote_displays.erase(client_uuid);
      return false;
    }
    remote.mode = mode;
    publish_remote_ids();
    return true;
  }

  std::optional<std::pair<int, int>> remote_layout_size(const std::string &, const remote_display_topology::mode_t &mode) {
    // Desktop coordinates are in points, which the display scale sets.
    const auto size = scaled_size(mode.width, mode.height);
    return std::pair {size.width, size.height};
  }

  void remote_resolve_mode(const std::string &, remote_display_topology::mode_t &mode) {
    mode.hdr = mode.hdr && can_make_hdr();
  }

  bool remote_apply_composed_topology(const std::vector<remote_display_topology::node_t> &composed) {
    std::lock_guard lock {remote_mutex};
    CGDisplayConfigRef config;
    if (CGBeginDisplayConfiguration(&config) != kCGErrorSuccess) {
      return false;
    }
    for (const auto &node : composed) {
      CGDirectDisplayID id = kCGNullDirectDisplay;
      if (node.preexisting) {
        id = static_cast<CGDirectDisplayID>(std::strtoul(node.device_id.c_str(), nullptr, 10));
      } else if (const auto remote = remote_displays.find(node.id); remote != remote_displays.end() && remote->second.display) {
        id = remote->second.display->id;
      }
      if (node.active && id != kCGNullDirectDisplay && is_active(id)) {
        CGConfigureDisplayOrigin(config, id, node.x, node.y);
      }
    }
    // Like the game's virtual display, the arrangement lasts only while Sunshine Enhanced runs.
    return CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly) == kCGErrorSuccess;
  }

  std::optional<std::string> remote_exact_capture_output(const std::string &client_uuid, const remote_display_topology::mode_t &) {
    std::lock_guard lock {remote_mutex};
    const auto remote = remote_displays.find(client_uuid);
    if (remote == remote_displays.end() || !remote->second.display || !is_active(remote->second.display->id)) {
      return std::nullopt;
    }
    // Ready once the display is online in the mode it was created with; macOS offers no other.
    const auto id = remote->second.display->id;
    if (current_pixels(id) != std::pair {remote->second.display->pixel_width, remote->second.display->pixel_height}) {
      return std::nullopt;
    }
    // platf::display_names() names displays by their ID.
    return std::to_string(id);
  }

  bool remote_remove_owned_display(const std::string &client_uuid) {
    std::lock_guard lock {remote_mutex};
    remote_displays.erase(client_uuid);
    publish_remote_ids();
    return true;
  }

  std::vector<remote_display_topology::node_t> remote_baseline() {
    std::vector<remote_display_topology::node_t> baseline;
    for (const auto id : display_list(CGGetActiveDisplayList)) {
      if (is_remote_display(id)) {
        continue;
      }
      const CGRect bounds = CGDisplayBounds(id);
      const auto [pixel_width, pixel_height] = current_pixels(id);
      remote_display_topology::node_t node;
      node.id = node.device_id = std::to_string(id);
      node.label = display_label(id);
      node.preexisting = true;
      node.physical = id != current_id.load();
      node.active = true;
      node.primary = CGDisplayIsMain(id);
      // Desktop coordinates are in points, while modes are in pixels.
      node.x = static_cast<int>(bounds.origin.x);
      node.y = static_cast<int>(bounds.origin.y);
      node.configured_mode = {
        .width = static_cast<int>(pixel_width),
        .height = static_cast<int>(pixel_height),
        .refresh_hz = current_refresh_hz(id),
      };
      node.layout_width = static_cast<int>(bounds.size.width);
      node.layout_height = static_cast<int>(bounds.size.height);
      baseline.push_back(std::move(node));
    }
    return baseline;
  }

  bool is_remote_display(const std::uint32_t display_id) {
    std::lock_guard lock {remote_ids_mutex};
    return std::find(remote_ids.begin(), remote_ids.end(), display_id) != remote_ids.end();
  }

  bool is_hdr_display(const std::uint32_t display_id) {
    if (display_id == current_id.load()) {
      return current_hdr.load();
    }
    std::lock_guard lock {remote_ids_mutex};
    return std::find(remote_hdr_ids.begin(), remote_hdr_ids.end(), display_id) != remote_hdr_ids.end();
  }

  namespace {
    // Changes arrive in bursts (a reopened lid adds a display, then macOS rearranges and picks modes),
    // so wait for them to stop before acting.
    constexpr auto settle_delay = 750ms;

    std::atomic<std::uint64_t> change_generation {0};
    std::atomic<std::uint64_t> settled_generation {0};
    std::atomic<std::uint32_t> pending_flags {0};

    // Off the main thread: the callback arrives there, and the work below can wait seconds for
    // displays, during which the event loop the display configuration depends on must keep running.
    dispatch_queue_t reconcile_queue() {
      static dispatch_queue_t queue = dispatch_queue_create("io.github.Dey410.sunshine-enhanced.display-changes", DISPATCH_QUEUE_SERIAL);
      return queue;
    }

    /// Put a display of Sunshine Enhanced's back in the mode it was made with, if macOS picked another.
    void keep_created_mode(const virtual_display_t &display) {
      if (display.pixel_width == 0 || !is_active(display.id) || current_pixels(display.id) == std::pair {display.pixel_width, display.pixel_height}) {
        return;
      }
      BOOST_LOG(info) << "Virtual display: macOS changed display "sv << display.id << "'s mode; putting back "sv << display.pixel_width << 'x' << display.pixel_height;
      select_mode(display.id, display.pixel_width, display.pixel_height, display.mode_width, display.mode_height);
    }

    std::pair<std::vector<CGDirectDisplayID>, bool> exclusive_keep_on(const CGDirectDisplayID stream_display, const std::vector<CGDirectDisplayID> &candidates) {
      std::vector<CGDirectDisplayID> keep_on {stream_display};
      for (const auto id : candidates) {
        if (is_own_display(id)) {
          keep_on.push_back(id);
        }
      }
      std::lock_guard lock {remote_ids_mutex};
      keep_on.insert(keep_on.end(), remote_ids.begin(), remote_ids.end());
      return {std::move(keep_on), remote_displays_pending > 0};
    }

    /**
     * @brief Turn off displays that came back on while the exclusive layout is in effect.
     * @details Call with state_mutex held. Safeguards are updated before anything is turned off.
     */
    void enforce_exclusive_layout(virtual_display_t &display, const std::chrono::steady_clock::time_point noticed) {
      const auto active = display_list(CGGetActiveDisplayList);
      const auto [keep_on, pending] = exclusive_keep_on(display.id, active);
      const auto plan = macos_display_policy::plan_exclusive_layout(active, keep_on, display.turned_off, pending);
      if (plan.turn_off.empty() || display.gave_up_enforcing) {
        return;
      }
      if (!display.enforce_budget.try_spend(std::chrono::steady_clock::now())) {
        display.gave_up_enforcing = true;
        BOOST_LOG(error) << "Virtual display: display(s) "sv << format_ids(plan.turn_off)
                         << " keep turning back on, so they'll stay on for the rest of this session. Start a new stream to try the Exclusive layout again"sv;
        return;
      }

      // Safeguards first, and only for displays they don't cover yet. Turning displays back off
      // that are already covered needs a running helper too: one that couldn't start, or the
      // helper's own failure, would leave nothing to turn them back on.
      using macos_display_policy::cover_result_e;
      auto covered = display.turned_off;
      covered.insert(covered.end(), plan.newly_tracked.begin(), plan.newly_tracked.end());
      auto result = cover_result_e::turned_off;
      if (!plan.newly_tracked.empty() || !display.watchdog.running()) {
        if (!display.turned_off_modes) {
          display.turned_off_modes = std::make_shared<saved_modes_t>();
        }
        for (const auto id : plan.newly_tracked) {
          display.turned_off_modes->add(id);
        }
        result = macos_display_policy::cover_and_turn_off(safeguard_ops(display), display.watchdog, display.turned_off, covered, plan.turn_off);
      } else if (!set_displays_enabled(plan.turn_off, false)) {
        result = cover_result_e::turn_off_failed;
      }
      if (result == cover_result_e::safeguards_failed) {
        BOOST_LOG(warning) << "Virtual display: couldn't prepare to turn display(s) "sv << format_ids(plan.turn_off) << " back on, so they stay on"sv;
        return;
      }
      if (result != cover_result_e::turned_off) {
        BOOST_LOG(warning) << "Virtual display: couldn't turn off display(s) "sv << format_ids(plan.turn_off);
        return;
      }
      display.turned_off = std::move(covered);
      wait_until([&display, &plan]() {
        return CGDisplayIsMain(display.id) && std::none_of(plan.turn_off.begin(), plan.turn_off.end(), is_active);
      },
                 3s);
      const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - noticed);
      BOOST_LOG(info) << "Virtual display: display(s) "sv << format_ids(plan.turn_off) << " came on during the session; turned them off for the Exclusive layout "sv
                      << elapsed.count() << " ms after macOS reported it"sv;
    }

    /// Call with state_mutex held.
    bool exclusive_in_effect() {
      return current && current->exclusive;
    }

    void reconcile_after_display_change(const std::uint32_t flags) {
      // Only a display arriving or leaving makes macOS pick new modes; a mode change on its own may
      // be the user's choice, so leave it alone.
      const bool displays_changed = (flags & (kCGDisplayAddFlag | kCGDisplayRemoveFlag | kCGDisplayEnabledFlag | kCGDisplayDisabledFlag)) != 0;
      // Displays moving with none arriving or leaving is the user arranging them (or Sunshine Enhanced
      // putting the virtual display back); macOS's own rearranging comes with displays changing.
      const bool rearranged = !displays_changed && (flags & (kCGDisplayMovedFlag | kCGDisplaySetMainFlag)) != 0;
      {
        std::lock_guard lock {state_mutex};
        if (exclusive_in_effect()) {
          enforce_exclusive_layout(*current, std::chrono::steady_clock::now());
        }
        if (current) {
          if (displays_changed) {
            keep_created_mode(*current);
          }
          if (rearranged && placement_remembered(current->layout)) {
            record_position(*current);
          }
        }
      }
      if (displays_changed) {
        std::lock_guard lock {remote_mutex};
        for (const auto &[_, remote] : remote_displays) {
          if (remote.display) {
            keep_created_mode(*remote.display);
          }
        }
      }
    }

    /// Enforce the exclusive layout again soon, as once a Remote Monitor it waited for is published.
    void request_exclusive_enforcement() {
      const auto noticed = std::chrono::steady_clock::now();
      dispatch_async(reconcile_queue(), ^{
        std::lock_guard lock {state_mutex};
        if (exclusive_in_effect()) {
          enforce_exclusive_layout(*current, noticed);
        }
      });
    }

    void display_reconfigured(CGDirectDisplayID, const CGDisplayChangeSummaryFlags flags, void *) {
      if (flags & kCGDisplayBeginConfigurationFlag) {
        return;
      }
      // A display coming on, as when the lid opens, shows on screen until it's turned off again, so
      // don't wait for the changes to settle for that: macOS has already made it the main display.
      // The settled pass below catches anything this misses while macOS is still rearranging.
      if (flags & (kCGDisplayAddFlag | kCGDisplayEnabledFlag)) {
        request_exclusive_enforcement();
      }
      pending_flags.fetch_or(static_cast<std::uint32_t>(flags));
      const auto generation = ++change_generation;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, std::chrono::nanoseconds {settle_delay}.count()), reconcile_queue(), ^{
        if (change_generation.load() != generation) {
          return;  // a later change restarted the wait
        }
        reconcile_after_display_change(pending_flags.exchange(0));
        // Changes made while reconciling start another wait; until it ends, nothing has settled.
        if (change_generation.load() == generation) {
          settled_generation = generation;
        }
      });
    }
  }  // namespace

  void watch_display_changes() {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (CGDisplayRegisterReconfigurationCallback(display_reconfigured, nullptr) != kCGErrorSuccess) {
        BOOST_LOG(warning) << "Virtual display: couldn't watch for display changes; displays that come back on during a stream will stay on"sv;
      }
    });
  }

  bool display_changes_settled() {
    return settled_generation.load() == change_generation.load();
  }

  bool display_restore_settled() {
    return removals_in_progress.load() == 0 && !awaiting_wake.load() &&
           restore_follow_up_done.load() == restore_follow_up_generation.load() && display_changes_settled();
  }

  void recover_disabled_displays() {
    dispatch_async(dispatch_get_main_queue(), ^{
      // Not under state_mutex, which removing a display holds for seconds.
      if (current_id.load() != kCGNullDirectDisplay) {
        return;
      }
      macos_display_policy::restore_lock_t lock;
      if (!lock.try_acquire(marker_path().string() + ".lock")) {
        return;  // A live session or its helper owns recovery.
      }
      const auto ids = read_marker();
      if (ids.empty()) {
        return;
      }
      const auto [online, offline] = split_offline(ids);
      if (online.empty()) {
        return;  // still offline; checked again when the lid opens or at the next launch
      }
      // Usually a monitor that came on after its stream gave up waiting for it.
      if (std::all_of(online.begin(), online.end(), [](const CGDirectDisplayID id) {
            return is_gone(id) || (is_active(id) && !CGDisplayIsAsleep(id));
          })) {
        BOOST_LOG(info) << "Virtual display: displays "sv << format_ids(online) << " that an earlier stream turned off are already back on"sv;
        settle_marker(offline);
        return;
      }
      BOOST_LOG(warning) << "Virtual display: turning back on displays that were left off"sv;
      if (turn_on(online)) {
        settle_marker(offline);
      } else {
        // The previous helper may have died along with the service. Hand off
        // the startup lock before returning, just as at the end of a stream.
        watchdog_t helper;
        if (!hand_off_restore(lock, helper, ids)) {
          BOOST_LOG(error) << "Virtual display: restore failed; keeping the marker for the next launch"sv;
        }
      }
    });
  }

  int run_restore_watchdog(int argc, char *argv[]) {
    // Survive "killall Sunshine Enhanced" and hangups: the main process's exit is what this waits for.
    std::signal(SIGINT, SIG_IGN);
    std::signal(SIGTERM, SIG_IGN);
    std::signal(SIGHUP, SIG_IGN);

    std::vector<CGDirectDisplayID> ids;
    if (argc < 4) return 1;
    const int inherited = std::atoi(argv[2]);
    if (inherited < 3 || fcntl(inherited, F_GETFD) == -1) return 1;
    macos_display_policy::restore_lock_t lock(inherited);
    for (int i = 3; i < argc; ++i) {
      ids.push_back(static_cast<CGDirectDisplayID>(std::strtoul(argv[i], nullptr, 10)));
    }

    char message = 0;
    ssize_t count;
    do {
      count = read(STDIN_FILENO, &message, 1);
    } while (count < 0 && errno == EINTR);
    if (count == 1 && message == 'd') {
      return 0;  // Sunshine Enhanced turned them back on itself
    }

    // Sunshine Enhanced exited without restoring them, or gave up waiting for a slow monitor.
    // Display configuration needs an AppKit session.
    ensure_appkit_session();
    pump_events(500ms);
    macos_display_policy::restore_with_backoff(
      lock, marker_path().string() + ".lock", std::move(ids), read_marker,
      [](const auto &pending) {
        const auto [online, offline] = split_offline(pending);
        if (!turn_on(online, pump_until)) return false;
        pump_events(1s);
        // Not settle_marker(): this process has no log to write to.
        if (offline.empty()) {
          remove_marker();
        } else {
          write_marker(offline);
        }
        return true;
      },
      pump_events);
    return 0;
  }
}  // namespace platf::macos_virtual_display
