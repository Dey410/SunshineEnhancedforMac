/**
 * @file src/platform/macos/display_off.mm
 * @brief Turning the Mac's displays off after the last stream ends because its client disconnected.
 */
// standard includes
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <utility>

// platform includes
#include <CoreGraphics/CoreGraphics.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

// local includes
#include "display_off.h"
#include "display_policy.h"
#include "src/config.h"
#include "src/logging.h"
#include "virtual_display.h"

extern char **environ;

using namespace std::literals;

namespace platf::display_off {
  namespace {
    namespace policy = macos_display_policy;
    using clock = policy::clock;

    std::mutex generation_mutex;
    std::uint64_t generation = 0;  ///< Each call bumps it, which stops the checks of earlier calls.

    dispatch_queue_t queue() {
      static dispatch_queue_t queue = dispatch_queue_create("io.github.Dey410.sunshine-enhanced.display-off", DISPATCH_QUEUE_SERIAL);
      return queue;
    }

    bool still_current(const std::uint64_t checked) {
      std::lock_guard lock {generation_mutex};
      return generation == checked;
    }

    /// How long since the last keyboard, mouse, or trackpad event, as the HID system counts them.
    clock::duration input_idle() {
      const double seconds = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState, kCGAnyInputEventType);
      return std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(seconds));
    }

    /**
     * @brief Turn every display off, as macOS does when the display sleep timer runs out.
     * @details macOS has no public API for display sleep, so this runs `pmset displaysleepnow`, Apple's
     *          own command for it. It needs no root and works on Apple silicon, where pmset asks
     *          WindowServer (SkyLight's SLSDisplayManagerRequestDisplaysIdle, which pmset links).
     *          Calling that ourselves would be private API, and the older way, setting
     *          IODisplayWrangler's IORequestIdle property, dates from Intel Macs. pmset keeps doing
     *          whatever the current macOS needs, so it's the most robust choice.
     *          Whether the Mac locks too follows the user's Lock Screen setting for requiring a
     *          password after the display turns off.
     * @return Whether pmset succeeded.
     */
    bool turn_displays_off() {
      char program[] = "pmset";
      char argument[] = "displaysleepnow";
      char *argv[] = {program, argument, nullptr};

      posix_spawnattr_t attributes;
      posix_spawnattr_init(&attributes);
      // Don't hand the service's sockets and files to pmset.
      posix_spawnattr_setflags(&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT);
      posix_spawn_file_actions_t actions;
      posix_spawn_file_actions_init(&actions);
      for (const int fd : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) {
        posix_spawn_file_actions_addopen(&actions, fd, "/dev/null", fd == STDIN_FILENO ? O_RDONLY : O_WRONLY, 0);
      }
      pid_t pid = -1;
      const int spawned = posix_spawn(&pid, "/usr/bin/pmset", &actions, &attributes, argv, environ);
      posix_spawn_file_actions_destroy(&actions);
      posix_spawnattr_destroy(&attributes);
      if (spawned != 0) {
        BOOST_LOG(warning) << "Couldn't run pmset to turn the displays off: "sv << std::strerror(spawned);
        return false;
      }

      int status = 0;
      while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
          BOOST_LOG(warning) << "Couldn't wait for pmset to turn the displays off: "sv << std::strerror(errno);
          return false;
        }
      }
      if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        BOOST_LOG(warning) << "pmset couldn't turn the displays off (status "sv << status << ')';
        return false;
      }
      return true;
    }

    void check_soon(std::uint64_t checked, std::shared_ptr<policy::display_off_after_disconnect_t> plan, clock::time_point disconnected_at, std::function<stream_activity_t()> activity) {
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), queue(), ^{
        if (!still_current(checked)) {
          return;
        }
        const auto now = clock::now();
        const auto streams = activity();
        const policy::display_off_inputs_t inputs {
          .now = now,
          .enabled = config::sunshine.display_off_on_client_disconnect,
          .stream_running = streams.running,
          .launch_pending = streams.launching,
          .local_input = policy::local_input_since_disconnect(input_idle(), now - disconnected_at),
          .virtual_display_up = macos_virtual_display::active_display_id().has_value(),
          .displays_settled = macos_virtual_display::display_restore_settled(),
        };
        switch (plan->next(inputs)) {
          case policy::display_off_step_e::wait:
            check_soon(checked, plan, disconnected_at, activity);
            return;
          case policy::display_off_step_e::turn_off:
            if (turn_displays_off()) {
              BOOST_LOG(info) << "Turned the displays off after the client disconnected; again once the paused session's virtual display is removed"sv;
            }
            check_soon(checked, plan, disconnected_at, activity);
            return;
          case policy::display_off_step_e::turn_off_and_finish:
            if (turn_displays_off()) {
              BOOST_LOG(info) << "Turned the displays off after the client disconnected"sv;
            }
            return;
          case policy::display_off_step_e::cancel:
            if (!inputs.enabled) {
              BOOST_LOG(info) << "Leaving the displays on: display_off_on_client_disconnect was turned off"sv;
            } else if (inputs.stream_running) {
              BOOST_LOG(info) << "Leaving the displays on: a stream started"sv;
            } else {
              BOOST_LOG(info) << "Leaving the displays on: the Mac was used after the client disconnected"sv;
            }
            return;
        }
      });
    }
  }  // namespace

  void after_client_disconnect(std::function<stream_activity_t()> activity) {
    std::uint64_t checked;
    {
      std::lock_guard lock {generation_mutex};
      checked = ++generation;
    }
    const auto disconnected_at = clock::now();
    BOOST_LOG(info) << "The client disconnected; turning the displays off in "sv
                    << std::chrono::duration_cast<std::chrono::seconds>(policy::display_off_after_disconnect_t::grace).count()
                    << " s unless the Mac is used or a stream starts (display_off_on_client_disconnect)"sv;
    check_soon(checked, std::make_shared<policy::display_off_after_disconnect_t>(disconnected_at), disconnected_at, std::move(activity));
  }
}  // namespace platf::display_off
