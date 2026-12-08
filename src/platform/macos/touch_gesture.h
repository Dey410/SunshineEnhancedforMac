/**
 * @file src/platform/macos/touch_gesture.h
 * @brief Framework-free recognizer that turns a client's touches into the pointer, scroll, and
 *        gesture events a Mac trackpad and mouse would produce.
 * @details The emulated touch path uses this when the macOS 27 virtual touchscreen is not
 *          available. It knows nothing of Core Graphics, so the unit tests drive it with plain
 *          points and times; input.cpp turns its actions into CGEvents.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <vector>

namespace platf::macos_touch_gesture {
  /// The clock every touch and tick is timed with.
  using time_point = std::chrono::steady_clock::time_point;

  /// A point in global display points.
  struct point_t {
    double x {};  ///< Horizontal position, growing to the right.
    double y {};  ///< Vertical position, growing downward.

    /// Compares both coordinates.
    bool operator==(const point_t &) const = default;
  };

  /// The phase of a continuous scroll or gesture, as macOS phases trackpad events.
  enum class phase_e {
    may_begin,  ///< Fingers touched and may start scrolling.
    began,  ///< The first event of the gesture.
    changed,  ///< An update with movement.
    ended,  ///< The fingers lifted.
    cancelled,  ///< The gesture stopped without finishing, such as a cancelled touch.
  };

  /// A mouse button.
  enum class button_e {
    left,  ///< The primary button.
    right,  ///< The secondary button, which opens context menus.
  };

  /// What one finger moving right away does where it lands.
  enum class target_e {
    scroll,  ///< Scrolls the content under the finger, as on an iPad.
    scroll_vertical,  ///< Text and lists, which scroll only up and down: moving sideways drags, to select text or move an item, as on Windows.
    drag,  ///< Presses and drags, for title bars, sliders, scroll bars, and the Dock.
  };

  /// The direction of a system swipe across Spaces or into Mission Control.
  enum class swipe_motion_e {
    horizontal,  ///< Between Spaces and full-screen apps.
    vertical,  ///< Up into Mission Control, or down into App Exposé.
  };

  /// One event for the platform layer to post.
  struct action_t {
    /// The kind of event.
    enum class kind_e {
      move,  ///< Moves the pointer to point with no button held.
      button_down,  ///< Presses button at point; clicks is the click count.
      button_drag,  ///< Moves the pointer to point with button held.
      button_up,  ///< Releases button at point; clicks is the click count.
      scroll,  ///< Scrolls by delta at the pointer; phase is the scroll phase.
      momentum,  ///< Scrolls by delta after the fingers lifted; phase is the momentum phase.
      magnify,  ///< Changes magnification by value around point.
      rotate,  ///< Rotates by value degrees counter-clockwise around point.
      swipe,  ///< A system swipe in motion; value is its progress, velocity its speed when it ends.
    };

    kind_e kind {kind_e::move};  ///< The kind of event.
    phase_e phase {phase_e::changed};  ///< The phase, for scroll, momentum, magnify, rotate, and swipe.
    point_t point {};  ///< Where the event happens, for pointer, magnify, and rotate events.
    point_t delta {};  ///< Scroll movement in points; positive moves the content right and down.
    button_e button {button_e::left};  ///< The button, for button events.
    int clicks {1};  ///< The click count, for button events.
    double value {};  ///< Magnification change, rotation in degrees, or swipe progress.
    double velocity {};  ///< Swipe progress per second, set when a swipe ends.
    swipe_motion_e motion {swipe_motion_e::horizontal};  ///< The direction, for swipes.

    /// Compares every field.
    bool operator==(const action_t &) const = default;
  };

  /// Thresholds and timings, in points and milliseconds.
  struct config_t {
    double slop {10};  ///< Movement a finger may make and still tap or hold.
    std::chrono::milliseconds drag_hold {300};  ///< Holding still this long makes the next movement drag.
    std::chrono::milliseconds menu_hold {600};  ///< Holding still this long, then lifting without moving, right-clicks.
    std::chrono::milliseconds tap_max {350};  ///< Longest two-finger tap that right-clicks.
    std::chrono::milliseconds multi_click_delay {500};  ///< Most time between taps of a double or triple click.
    double multi_click_distance {16};  ///< Farthest taps of a double or triple click may land apart.
    double pinch_slop {12};  ///< Change in the distance between two fingers that starts a magnify.
    double rotate_slop {14};  ///< Distance two fingers turn along their circle that starts a rotation.
    double swipe_slop {24};  ///< Movement of three or more fingers that starts a system swipe.
    double swipe_distance {600};  ///< Movement that makes a whole system swipe, such as one Space.
    double momentum_min_speed {150};  ///< Slowest lift, in points per second, that keeps scrolling.
    double momentum_stop_speed {12};  ///< Speed, in points per second, where momentum stops.
    double momentum_decay {0.998};  ///< Share of momentum speed kept each millisecond.
    std::chrono::milliseconds frame {8};  ///< Time between momentum events.
    std::chrono::milliseconds velocity_window {80};  ///< Movement this recent sets the lift speed.
    std::chrono::milliseconds velocity_stale {60};  ///< A finger still this long before lifting has no speed.
  };

  /// Finds what a single finger landing at a point should do when it moves right away.
  using hit_test_t = std::function<target_e(point_t)>;

  /// How far a still finger has come toward what holding it does.
  enum class press_stage_e {
    filling,  ///< Not held long enough yet: moving scrolls, or drags where hit_test() says so.
    drag_ready,  ///< Held past config_t::drag_hold: moving drags.
    menu_ready,  ///< Held past config_t::menu_hold: lifting without moving right-clicks.
  };

  /**
   * @brief The stage a still finger has reached.
   * @param config The thresholds the recognizer uses.
   * @param held How long the finger has been down.
   * @return The stage.
   */
  press_stage_e press_stage(const config_t &config, std::chrono::steady_clock::duration held);

  /// What the touch feedback shows for the gesture in progress, as Windows shows its touches.
  struct feedback_t {
    /// What the finger is doing.
    enum class kind_e {
      none,  ///< Nothing to show: no finger is down, or the fingers scroll, pinch, or swipe.
      press,  ///< One finger is down and still, so holding it can drag or right-click.
      drag,  ///< One finger drags with the left button held.
    };

    kind_e kind {kind_e::none};  ///< What the finger is doing.
    point_t point {};  ///< Where a press touched, or where a drag is now.
    time_point since {};  ///< When the finger touched.

    /// Compares every field.
    bool operator==(const feedback_t &) const = default;
  };

  /**
   * @brief Recognizes taps, scrolls, drags, pinches, rotations, and system swipes from touches.
   * @details Feed it every touch of one client in order, with the time each arrived, and call
   *          tick() by next_deadline() so momentum keeps going without new touches. Each call returns the events to post, in order.
   *
   *          - One finger: a tap clicks (taps in a row double or triple click). Moving right
   *            away scrolls, or drags where hit_test() says so; in text and lists, moving
   *            sideways right away drags, to select text or move an item. Holding still, then
   *            moving, drags however long the hold, to move files or windows. Holding longer,
   *            then lifting without moving, right-clicks. Tapping, then touching again and
   *            moving, drags with the next click count, to select words or lines.
   *          - Two fingers: a tap right-clicks; moving together scrolls; spreading magnifies;
   *            turning rotates.
   *          - Three or more fingers: a system swipe, across Spaces or into Mission Control.
   *          - Scrolls keep their speed after the fingers lift and slow down, and touching again
   *            stops them.
   */
  class recognizer_t {
  public:
    /**
     * @brief Makes a recognizer.
     * @param config Thresholds and timings.
     * @param hit_test What one finger moving right away does where it lands; scrolls if empty.
     */
    explicit recognizer_t(config_t config = {}, hit_test_t hit_test = {});

    /**
     * @brief A finger touched.
     * @param id The client's id for the finger.
     * @param point Where it touched.
     * @param now When it touched.
     * @return The events to post.
     */
    std::vector<action_t> down(std::uint32_t id, point_t point, time_point now);

    /**
     * @brief A finger moved.
     * @param id The client's id for the finger.
     * @param point Where it is now.
     * @param now When it moved.
     * @return The events to post.
     */
    std::vector<action_t> move(std::uint32_t id, point_t point, time_point now);

    /**
     * @brief A finger lifted.
     * @param id The client's id for the finger.
     * @param point Where it lifted.
     * @param now When it lifted.
     * @return The events to post.
     */
    std::vector<action_t> up(std::uint32_t id, point_t point, time_point now);

    /**
     * @brief The client cancelled a finger, so it means nothing: no click, no momentum.
     * @param id The client's id for the finger.
     * @param now When it was cancelled.
     * @return The events to post, which release anything held.
     */
    std::vector<action_t> cancel(std::uint32_t id, time_point now);

    /**
     * @brief Cancels every finger and stops momentum.
     * @param now When they were cancelled.
     * @return The events to post, which release anything held.
     */
    std::vector<action_t> cancel_all(time_point now);

    /**
     * @brief Advances momentum to now.
     * @param now The current time.
     * @return The events to post.
     */
    std::vector<action_t> tick(time_point now);

    /**
     * @brief When tick() next has something to do.
     * @return The time, or nothing while only new touches can change anything.
     */
    std::optional<time_point> next_deadline() const;

    /// The number of fingers down.
    std::size_t fingers() const {
      return fingers_.size();
    }

    /**
     * @brief What the touch feedback should show now.
     * @details A press shows from the moment one finger touches until it moves, lifts, or
     *          another finger joins; a drag shows while it lasts. Scrolls, pinches, and swipes
     *          move the content under the fingers, so they show nothing.
     * @return The feedback.
     */
    feedback_t feedback() const;

    /**
     * @brief The thresholds and timings this recognizer uses.
     * @return The configuration.
     */
    const config_t &config() const {
      return config_;
    }

  private:
    enum class mode_e {
      idle,  ///< No finger is down.
      pending,  ///< Fingers are down, and what they mean isn't known yet.
      scroll,  ///< Fingers scroll.
      drag,  ///< One finger drags with the left button held.
      pinch,  ///< Two fingers magnify or rotate.
      swipe,  ///< Three or more fingers make a system swipe.
      done,  ///< The gesture is over; the fingers still down are ignored.
    };

    struct finger_t {
      point_t start;  ///< Where it touched, or where the current gesture started counting.
      point_t last;  ///< Where it last was.
      time_point down_time;  ///< When it touched.
    };

    struct sample_t {
      time_point time;
      point_t position;
    };

    point_t centroid() const;
    point_t start_centroid() const;
    void restart_fingers();
    void add_sample(time_point now, point_t position);
    point_t velocity(time_point now) const;
    double swipe_progress(point_t travel) const;
    void finish_gesture(std::vector<action_t> &actions, time_point now, bool cancelled);
    void stop_momentum(std::vector<action_t> &actions);
    void cancel_may_begin(std::vector<action_t> &actions);
    void click(std::vector<action_t> &actions, point_t point, time_point now);
    void begin_multi_finger(std::vector<action_t> &actions, time_point now);
    void start_scroll(std::vector<action_t> &actions, point_t travel, time_point since, time_point now);
    void start_drag(std::vector<action_t> &actions, const finger_t &finger, point_t point, int clicks);
    void classify_pair(std::vector<action_t> &actions, std::uint32_t id, time_point now);
    void update_pinch(std::vector<action_t> &actions);

    config_t config_;
    hit_test_t hit_test_;

    std::map<std::uint32_t, finger_t> fingers_;
    mode_e mode_ {mode_e::idle};
    std::size_t max_fingers_ {};  ///< Most fingers down at once in this gesture.
    std::uint32_t primary_ {};  ///< The finger a one-finger gesture follows.
    target_e target_ {target_e::scroll};  ///< What the first finger does when it moves right away.
    bool tap_ok_ {};  ///< Nothing has moved or held long enough yet, so lifting can still tap.
    bool may_begin_ {};  ///< A scroll may_begin went out, so a scroll began or cancelled follows.
    int followup_clicks_ {};  ///< Click count a drag gets when this touch followed a tap; 0 if none.
    int drag_clicks_ {1};  ///< Click count of the drag in progress.
    time_point multi_start_ {};  ///< When the latest of several fingers touched.
    point_t anchor_ {};  ///< Where the pointer is for a scroll, pinch, or two-finger tap.

    // Scrolls and swipes.
    point_t travel_ {};  ///< Total movement of the gesture, for its speed.
    std::deque<sample_t> samples_;  ///< Recent travel, for the speed when the fingers lift.
    swipe_motion_e swipe_motion_ {swipe_motion_e::horizontal};

    // Two fingers deciding between a scroll and a pinch.
    std::uint32_t solo_id_ {};  ///< The finger that moved last.
    int solo_moves_ {};  ///< Moves in a row by that finger while the other reported none.

    // Pinches.
    std::uint32_t pinch_ids_[2] {};  ///< The two fingers of the pinch.
    double pinch_start_distance_ {};
    double pinch_last_distance_ {};
    double pinch_start_angle_ {};
    double pinch_last_angle_ {};
    bool magnifying_ {};
    bool rotating_ {};

    // Momentum.
    bool momentum_ {};
    point_t momentum_velocity_ {};
    time_point momentum_last_ {};

    // Taps in a row.
    int tap_count_ {};
    point_t last_tap_ {};
    time_point last_tap_time_ {};
  };
}  // namespace platf::macos_touch_gesture
