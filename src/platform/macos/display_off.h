/**
 * @file src/platform/macos/display_off.h
 * @brief Turning the Mac's displays off after the last stream ends because its client disconnected.
 */
#pragma once

// standard includes
#include <functional>

namespace platf::display_off {
  /// Whether a stream is running, or a client is starting one.
  struct stream_activity_t {
    bool running = false;  ///< A stream is running.
    bool launching = false;  ///< A client is starting a stream.
  };

  /**
   * @brief Turn the displays off a little after the last stream ended because its client disconnected.
   * @details For display_off_on_client_disconnect: macos_display_policy::display_off_after_disconnect_t
   *          decides when. Checks once a second on a background queue until the displays are off for
   *          good or it's cancelled. Calling it again starts over.
   * @param activity Whether a stream is running or starting. Called on the background queue.
   */
  void after_client_disconnect(std::function<stream_activity_t()> activity);
}  // namespace platf::display_off
