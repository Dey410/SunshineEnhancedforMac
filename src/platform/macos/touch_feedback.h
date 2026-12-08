/**
 * @file src/platform/macos/touch_feedback.h
 * @brief Shows where emulated touches land and what holding them does, as Windows shows its
 *        touches.
 * @details A click-through overlay window above every other window draws, at the finger:
 *          - a translucent circle once it has stayed put a moment, so a swipe shows nothing,
 *            and a quick tap flashes it as it lifts;
 *          - a ring that fills while it holds still, and turns the accent color once moving
 *            would drag (config_t::drag_hold);
 *          - a square once lifting without moving would right-click (config_t::menu_hold), as
 *            Windows shows for a press and hold;
 *          - an accent-colored circle that follows a drag.
 *          The screen capture includes the window, so the client sees it.
 */
#pragma once

// local includes
#include "src/platform/macos/touch_gesture.h"

namespace platf::macos_touch_feedback {
  /// Why the feedback changes, which decides how what showed goes away.
  enum class cause_e {
    touch,  ///< A finger touched, moved, or was cancelled: what showed goes away at once.
    lift,  ///< A finger lifted: what showed fades, and a quick tap flashes its circle.
  };

  /**
   * @brief Shows the feedback for the touch gesture in progress.
   * @details Safe to call from any thread, as often as touches arrive: the main thread draws
   *          only the latest feedback. The press stages run as animations from when the finger
   *          touched, so nothing needs to call this again for them.
   * @param feedback What the recognizer says the finger is doing.
   * @param config The recognizer's timings, for when a press reaches each stage.
   * @param cause Why the feedback changes.
   */
  void show(const macos_touch_gesture::feedback_t &feedback, const macos_touch_gesture::config_t &config, cause_e cause);

  /**
   * @brief What the overlay draws now. Call on the main thread.
   * @return The feedback the main thread last drew.
   */
  macos_touch_gesture::feedback_t shown();

  /**
   * @brief Whether the overlay window is on screen, fading out included. Call on the main thread.
   * @return Whether it is on screen.
   */
  bool visible();
}  // namespace platf::macos_touch_feedback
