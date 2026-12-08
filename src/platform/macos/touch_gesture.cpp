/**
 * @file src/platform/macos/touch_gesture.cpp
 * @brief Definitions for the framework-free touch gesture recognizer.
 */
// local includes
#include "touch_gesture.h"

// standard includes
#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace platf::macos_touch_gesture {
  namespace {
    using kind_e = action_t::kind_e;

    constexpr double pi = 3.14159265358979323846;

    double length(const point_t &p) {
      return std::hypot(p.x, p.y);
    }

    double distance(const point_t &a, const point_t &b) {
      return std::hypot(a.x - b.x, a.y - b.y);
    }

    double angle(const point_t &a, const point_t &b) {
      return std::atan2(b.y - a.y, b.x - a.x);
    }

    // Wraps an angle difference into -pi..pi, so turning past straight left doesn't jump.
    double wrap(double radians) {
      while (radians > pi) {
        radians -= 2 * pi;
      }
      while (radians < -pi) {
        radians += 2 * pi;
      }
      return radians;
    }

    double milliseconds(const std::chrono::steady_clock::duration d) {
      return std::chrono::duration<double, std::milli>(d).count();
    }

    action_t pointer(const kind_e kind, const point_t point, const button_e button = button_e::left, const int clicks = 1) {
      action_t action;
      action.kind = kind;
      action.point = point;
      action.button = button;
      action.clicks = clicks;
      return action;
    }

    action_t scrolling(const kind_e kind, const phase_e phase, const point_t delta) {
      action_t action;
      action.kind = kind;
      action.phase = phase;
      action.delta = delta;
      return action;
    }

    action_t gesture(const kind_e kind, const phase_e phase, const point_t point, const double value) {
      action_t action;
      action.kind = kind;
      action.phase = phase;
      action.point = point;
      action.value = value;
      return action;
    }

    // NSEvent rotation is counter-clockwise; with Y growing downward, a growing angle turns clockwise.
    double rotation_degrees(const double radians) {
      return -radians * 180 / pi;
    }
  }  // namespace

  press_stage_e press_stage(const config_t &config, const std::chrono::steady_clock::duration held) {
    if (held >= config.menu_hold) {
      return press_stage_e::menu_ready;
    }
    if (held >= config.drag_hold) {
      return press_stage_e::drag_ready;
    }
    return press_stage_e::filling;
  }

  recognizer_t::recognizer_t(config_t config, hit_test_t hit_test):
      config_ {config},
      hit_test_ {std::move(hit_test)} {
  }

  point_t recognizer_t::centroid() const {
    point_t sum;
    for (const auto &[id, finger] : fingers_) {
      sum.x += finger.last.x;
      sum.y += finger.last.y;
    }
    const auto count = static_cast<double>(std::max<std::size_t>(fingers_.size(), 1));
    return {sum.x / count, sum.y / count};
  }

  point_t recognizer_t::start_centroid() const {
    point_t sum;
    for (const auto &[id, finger] : fingers_) {
      sum.x += finger.start.x;
      sum.y += finger.start.y;
    }
    const auto count = static_cast<double>(std::max<std::size_t>(fingers_.size(), 1));
    return {sum.x / count, sum.y / count};
  }

  void recognizer_t::restart_fingers() {
    for (auto &[id, finger] : fingers_) {
      finger.start = finger.last;
    }
  }

  void recognizer_t::add_sample(const time_point now, const point_t position) {
    samples_.push_back({now, position});
    // Keep one sample at or past the window, so the speed covers the whole window.
    while (samples_.size() > 2 && now - samples_[1].time >= config_.velocity_window) {
      samples_.pop_front();
    }
  }

  point_t recognizer_t::velocity(const time_point now) const {
    if (samples_.size() < 2 || now - samples_.back().time > config_.velocity_stale) {
      return {};
    }
    const auto &first = samples_.front();
    const auto &last = samples_.back();
    const auto seconds = milliseconds(last.time - first.time) / 1000;
    if (seconds <= 0) {
      return {};
    }
    return {(last.position.x - first.position.x) / seconds, (last.position.y - first.position.y) / seconds};
  }

  double recognizer_t::swipe_progress(const point_t travel) const {
    // Fingers moving left or up make progress, like a trackpad swipe to the next Space or up
    // into Mission Control.
    const auto along = swipe_motion_ == swipe_motion_e::horizontal ? travel.x : travel.y;
    return -along / config_.swipe_distance;
  }

  void recognizer_t::cancel_may_begin(std::vector<action_t> &actions) {
    if (may_begin_) {
      may_begin_ = false;
      actions.push_back(scrolling(kind_e::scroll, phase_e::cancelled, {}));
    }
  }

  void recognizer_t::stop_momentum(std::vector<action_t> &actions) {
    if (momentum_) {
      momentum_ = false;
      actions.push_back(scrolling(kind_e::momentum, phase_e::ended, {}));
    }
  }

  void recognizer_t::click(std::vector<action_t> &actions, const point_t point, const time_point now) {
    const bool repeat = tap_count_ > 0 && now - last_tap_time_ <= config_.multi_click_delay &&
                        distance(point, last_tap_) <= config_.multi_click_distance;
    tap_count_ = repeat ? tap_count_ + 1 : 1;
    if (!repeat) {
      // Later taps are measured from the first, so a double click can't drift away.
      last_tap_ = point;
    }
    last_tap_time_ = now;
    actions.push_back(pointer(kind_e::button_down, point, button_e::left, tap_count_));
    actions.push_back(pointer(kind_e::button_up, point, button_e::left, tap_count_));
  }

  void recognizer_t::begin_multi_finger(std::vector<action_t> &actions, const time_point now) {
    multi_start_ = now;
    solo_moves_ = 0;
    restart_fingers();
    if (fingers_.size() == 2) {
      // Scrolls and pinches happen around the point between the fingers, so the pointer goes there.
      anchor_ = centroid();
      actions.push_back(pointer(kind_e::move, anchor_));
      if (!may_begin_) {
        may_begin_ = true;
        actions.push_back(scrolling(kind_e::scroll, phase_e::may_begin, {}));
      }
    } else {
      cancel_may_begin(actions);
    }
  }

  void recognizer_t::start_scroll(std::vector<action_t> &actions, const point_t travel, const time_point since, const time_point now) {
    mode_ = mode_e::scroll;
    tap_ok_ = false;
    may_begin_ = false;
    travel_ = travel;
    samples_.clear();
    add_sample(since, {});
    add_sample(now, travel_);
    actions.push_back(scrolling(kind_e::scroll, phase_e::began, travel_));
  }

  void recognizer_t::start_drag(std::vector<action_t> &actions, const finger_t &finger, const point_t point, const int clicks) {
    mode_ = mode_e::drag;
    tap_ok_ = false;
    drag_clicks_ = clicks;
    tap_count_ = 0;
    // Press where the finger touched, so the drag starts on what it touched.
    actions.push_back(pointer(kind_e::button_down, finger.start, button_e::left, clicks));
    actions.push_back(pointer(kind_e::button_drag, point, button_e::left, clicks));
  }

  void recognizer_t::classify_pair(std::vector<action_t> &actions, const std::uint32_t id, const time_point now) {
    solo_moves_ = id == solo_id_ ? solo_moves_ + 1 : 1;
    solo_id_ = id;

    const auto &a = fingers_.begin()->second;
    const auto &b = std::next(fingers_.begin())->second;
    const point_t moved_a {a.last.x - a.start.x, a.last.y - a.start.y};
    const point_t moved_b {b.last.x - b.start.x, b.last.y - b.start.y};
    const auto most = std::max(length(moved_a), length(moved_b));
    const auto least = std::min(length(moved_a), length(moved_b));
    if (most <= config_.slop) {
      return;
    }

    bool shape_changes;
    if (least < config_.slop / 2) {
      // One finger moved and the other hasn't. Each finger reports its own moves, so the other
      // may be about to, as in a scroll; wait for it unless it's clearly holding still.
      if (solo_moves_ < 3 && most < 4 * config_.slop) {
        return;
      }
      shape_changes = true;
    } else {
      // Both moved: the same way is a scroll, opposite ways or across is a pinch or rotation.
      const auto cosine = (moved_a.x * moved_b.x + moved_a.y * moved_b.y) / (length(moved_a) * length(moved_b));
      shape_changes = cosine < 0.5;
    }

    if (!shape_changes) {
      const auto c = centroid();
      const auto s = start_centroid();
      start_scroll(actions, {c.x - s.x, c.y - s.y}, multi_start_, now);
      return;
    }

    mode_ = mode_e::pinch;
    tap_ok_ = false;
    cancel_may_begin(actions);
    pinch_ids_[0] = fingers_.begin()->first;
    pinch_ids_[1] = std::next(fingers_.begin())->first;
    pinch_start_distance_ = std::max(distance(a.start, b.start), 1.0);
    pinch_last_distance_ = pinch_start_distance_;
    pinch_start_angle_ = angle(a.start, b.start);
    pinch_last_angle_ = pinch_start_angle_;
    magnifying_ = false;
    rotating_ = false;
    update_pinch(actions);
  }

  void recognizer_t::update_pinch(std::vector<action_t> &actions) {
    const auto a = fingers_.find(pinch_ids_[0]);
    const auto b = fingers_.find(pinch_ids_[1]);
    if (a == fingers_.end() || b == fingers_.end()) {
      return;
    }
    const auto now_distance = distance(a->second.last, b->second.last);
    const auto now_angle = angle(a->second.last, b->second.last);

    // Magnification follows the fingers: the changes multiply up to the ratio of their spread.
    if (!magnifying_ && std::abs(now_distance - pinch_start_distance_) >= config_.pinch_slop) {
      magnifying_ = true;
      actions.push_back(gesture(kind_e::magnify, phase_e::began, anchor_, now_distance / pinch_start_distance_ - 1));
      pinch_last_distance_ = now_distance;
    } else if (magnifying_ && now_distance != pinch_last_distance_ && pinch_last_distance_ > 0) {
      actions.push_back(gesture(kind_e::magnify, phase_e::changed, anchor_, now_distance / pinch_last_distance_ - 1));
      pinch_last_distance_ = now_distance;
    }

    // Rotation starts once the fingers turn far enough, and can join a magnify already going.
    if (!rotating_ && std::abs(wrap(now_angle - pinch_start_angle_)) * now_distance / 2 >= config_.rotate_slop) {
      rotating_ = true;
      actions.push_back(gesture(kind_e::rotate, phase_e::began, anchor_, rotation_degrees(wrap(now_angle - pinch_start_angle_))));
      pinch_last_angle_ = now_angle;
    } else if (rotating_ && now_angle != pinch_last_angle_) {
      actions.push_back(gesture(kind_e::rotate, phase_e::changed, anchor_, rotation_degrees(wrap(now_angle - pinch_last_angle_))));
      pinch_last_angle_ = now_angle;
    }
  }

  void recognizer_t::finish_gesture(std::vector<action_t> &actions, const time_point now, const bool cancelled) {
    const auto end_phase = cancelled ? phase_e::cancelled : phase_e::ended;
    switch (mode_) {
      case mode_e::pending:
        cancel_may_begin(actions);
        break;
      case mode_e::scroll: {
        actions.push_back(scrolling(kind_e::scroll, end_phase, {}));
        const auto speed = cancelled ? point_t {} : velocity(now);
        if (length(speed) >= config_.momentum_min_speed) {
          // Keep scrolling at the speed the fingers lifted with; tick() slows it down.
          momentum_ = true;
          momentum_velocity_ = speed;
          const auto frame_seconds = milliseconds(config_.frame) / 1000;
          momentum_last_ = now + config_.frame;
          actions.push_back(scrolling(kind_e::momentum, phase_e::began, {speed.x * frame_seconds, speed.y * frame_seconds}));
        }
        break;
      }
      case mode_e::drag:
        actions.push_back(pointer(kind_e::button_up, fingers_.contains(primary_) ? fingers_.at(primary_).last : anchor_, button_e::left, drag_clicks_));
        break;
      case mode_e::pinch:
        if (magnifying_) {
          actions.push_back(gesture(kind_e::magnify, end_phase, anchor_, 0));
        }
        if (rotating_) {
          actions.push_back(gesture(kind_e::rotate, end_phase, anchor_, 0));
        }
        magnifying_ = false;
        rotating_ = false;
        break;
      case mode_e::swipe: {
        auto action = gesture(kind_e::swipe, end_phase, {}, swipe_progress(travel_));
        action.motion = swipe_motion_;
        if (!cancelled) {
          action.velocity = swipe_progress(velocity(now));
        }
        actions.push_back(action);
        break;
      }
      default:
        break;
    }
    mode_ = mode_e::done;
  }

  std::vector<action_t> recognizer_t::down(const std::uint32_t id, const point_t point, const time_point now) {
    std::vector<action_t> actions;
    // Touching again stops scrolling that kept going after the last lift.
    stop_momentum(actions);

    if (fingers_.contains(id)) {
      // A repeated down for a finger already down is only a move.
      auto moved = move(id, point, now);
      actions.insert(actions.end(), moved.begin(), moved.end());
      return actions;
    }

    fingers_[id] = {point, point, now};
    max_fingers_ = std::max(max_fingers_, fingers_.size());

    switch (mode_) {
      case mode_e::idle:
        mode_ = mode_e::pending;
        max_fingers_ = 1;
        primary_ = id;
        tap_ok_ = true;
        may_begin_ = false;
        followup_clicks_ = tap_count_ > 0 && now - last_tap_time_ <= config_.multi_click_delay &&
                               distance(point, last_tap_) <= config_.multi_click_distance ?
                             tap_count_ + 1 :
                             0;
        target_ = hit_test_ ? hit_test_(point) : target_e::scroll;
        actions.push_back(pointer(kind_e::move, point));
        break;
      case mode_e::pending:
        begin_multi_finger(actions, now);
        break;
      case mode_e::scroll:
        if (fingers_.size() == 2) {
          // A second finger joins a one-finger scroll: end it and start counting a two-finger gesture.
          actions.push_back(scrolling(kind_e::scroll, phase_e::ended, {}));
          samples_.clear();
          mode_ = mode_e::pending;
          begin_multi_finger(actions, now);
        }
        break;
      default:
        break;  // Drags, pinches, and swipes ignore extra fingers.
    }
    return actions;
  }

  std::vector<action_t> recognizer_t::move(const std::uint32_t id, const point_t point, const time_point now) {
    std::vector<action_t> actions;
    const auto found = fingers_.find(id);
    if (found == fingers_.end()) {
      return actions;
    }
    auto &finger = found->second;
    const auto previous = finger.last;
    finger.last = point;
    const auto count = static_cast<double>(fingers_.size());
    // Each finger reports its own moves, so the fingers' average movement is each one's share.
    const point_t share {(point.x - previous.x) / count, (point.y - previous.y) / count};

    switch (mode_) {
      case mode_e::pending:
        if (fingers_.size() == 1) {
          if (distance(finger.start, point) <= config_.slop) {
            break;
          }
          const auto held = now - finger.down_time;
          const auto stage = press_stage(config_, held);
          const point_t travel {point.x - finger.start.x, point.y - finger.start.y};
          // Text and lists only scroll up and down, so a sideways start drags, as on Windows.
          const bool sideways = target_ == target_e::scroll_vertical && std::abs(travel.x) > std::abs(travel.y);
          if (followup_clicks_ > 0 && stage == press_stage_e::filling) {
            start_drag(actions, finger, point, followup_clicks_);
          } else if (stage != press_stage_e::filling || target_ == target_e::drag || sideways) {
            start_drag(actions, finger, point, 1);
          } else {
            // Count from where the finger touched, so the content stays under it.
            start_scroll(actions, travel, finger.down_time, now);
          }
        } else if (fingers_.size() == 2) {
          classify_pair(actions, id, now);
        } else {
          const auto c = centroid();
          const auto s = start_centroid();
          const point_t travel {c.x - s.x, c.y - s.y};
          if (length(travel) > config_.swipe_slop) {
            mode_ = mode_e::swipe;
            tap_ok_ = false;
            cancel_may_begin(actions);
            swipe_motion_ = std::abs(travel.x) >= std::abs(travel.y) ? swipe_motion_e::horizontal : swipe_motion_e::vertical;
            travel_ = travel;
            samples_.clear();
            add_sample(multi_start_, {});
            add_sample(now, travel_);
            auto action = gesture(kind_e::swipe, phase_e::began, {}, swipe_progress(travel_));
            action.motion = swipe_motion_;
            actions.push_back(action);
          }
        }
        break;
      case mode_e::scroll:
        if (share.x != 0 || share.y != 0) {
          travel_.x += share.x;
          travel_.y += share.y;
          add_sample(now, travel_);
          actions.push_back(scrolling(kind_e::scroll, phase_e::changed, share));
        }
        break;
      case mode_e::drag:
        if (id == primary_) {
          actions.push_back(pointer(kind_e::button_drag, point, button_e::left, drag_clicks_));
        }
        break;
      case mode_e::pinch:
        if (id == pinch_ids_[0] || id == pinch_ids_[1]) {
          update_pinch(actions);
        }
        break;
      case mode_e::swipe:
        if (share.x != 0 || share.y != 0) {
          travel_.x += share.x;
          travel_.y += share.y;
          add_sample(now, travel_);
          auto action = gesture(kind_e::swipe, phase_e::changed, {}, swipe_progress(travel_));
          action.motion = swipe_motion_;
          actions.push_back(action);
        }
        break;
      default:
        break;
    }
    return actions;
  }

  std::vector<action_t> recognizer_t::up(const std::uint32_t id, const point_t point, const time_point now) {
    std::vector<action_t> actions;
    const auto found = fingers_.find(id);
    if (found == fingers_.end()) {
      return actions;
    }
    found->second.last = point;
    const auto finger = found->second;

    switch (mode_) {
      case mode_e::pending:
        if (max_fingers_ == 1 && tap_ok_) {
          if (press_stage(config_, now - finger.down_time) == press_stage_e::menu_ready) {
            // A long press that lifts without moving right-clicks, as an iPad opens its menu.
            actions.push_back(pointer(kind_e::button_down, finger.start, button_e::right));
            actions.push_back(pointer(kind_e::button_up, finger.start, button_e::right));
          } else {
            click(actions, finger.start, now);
          }
        } else if (max_fingers_ == 2 && tap_ok_ && now - multi_start_ <= config_.tap_max) {
          cancel_may_begin(actions);
          actions.push_back(pointer(kind_e::button_down, anchor_, button_e::right));
          actions.push_back(pointer(kind_e::button_up, anchor_, button_e::right));
        }
        finish_gesture(actions, now, false);
        break;
      case mode_e::drag:
        if (id == primary_) {
          finish_gesture(actions, now, false);
        }
        break;
      case mode_e::pinch:
        if (id == pinch_ids_[0] || id == pinch_ids_[1]) {
          finish_gesture(actions, now, false);
        }
        break;
      case mode_e::scroll:
      case mode_e::swipe:
        finish_gesture(actions, now, false);
        break;
      default:
        break;
    }

    fingers_.erase(id);
    if (fingers_.empty()) {
      mode_ = mode_e::idle;
    }
    return actions;
  }

  std::vector<action_t> recognizer_t::cancel(const std::uint32_t id, const time_point now) {
    std::vector<action_t> actions;
    if (!fingers_.contains(id)) {
      return actions;
    }
    const bool follows = mode_ == mode_e::pending || mode_ == mode_e::scroll || mode_ == mode_e::swipe ||
                         (mode_ == mode_e::drag && id == primary_) ||
                         (mode_ == mode_e::pinch && (id == pinch_ids_[0] || id == pinch_ids_[1]));
    if (follows) {
      finish_gesture(actions, now, true);
    }
    fingers_.erase(id);
    if (fingers_.empty()) {
      mode_ = mode_e::idle;
    }
    return actions;
  }

  std::vector<action_t> recognizer_t::cancel_all(const time_point now) {
    std::vector<action_t> actions;
    stop_momentum(actions);
    if (!fingers_.empty()) {
      finish_gesture(actions, now, true);
    }
    fingers_.clear();
    mode_ = mode_e::idle;
    return actions;
  }

  std::vector<action_t> recognizer_t::tick(const time_point now) {
    std::vector<action_t> actions;
    if (momentum_ && now > momentum_last_) {
      // Catch up at most a few frames, so a late tick doesn't jump.
      const auto elapsed = std::min(milliseconds(now - momentum_last_), 4 * milliseconds(config_.frame));
      const auto kept = std::pow(config_.momentum_decay, elapsed);
      // Distance covered while the speed decays: the integral of v * decay^t over the elapsed time.
      const auto factor = (kept - 1) / std::log(config_.momentum_decay) / 1000;
      const point_t delta {momentum_velocity_.x * factor, momentum_velocity_.y * factor};
      momentum_velocity_ = {momentum_velocity_.x * kept, momentum_velocity_.y * kept};
      momentum_last_ = now;
      actions.push_back(scrolling(kind_e::momentum, phase_e::changed, delta));
      if (length(momentum_velocity_) < config_.momentum_stop_speed) {
        stop_momentum(actions);
      }
    }
    return actions;
  }

  feedback_t recognizer_t::feedback() const {
    if (mode_ == mode_e::pending && fingers_.size() == 1 && max_fingers_ == 1 && tap_ok_) {
      const auto &finger = fingers_.begin()->second;
      return {feedback_t::kind_e::press, finger.start, finger.down_time};
    }
    if (mode_ == mode_e::drag) {
      if (const auto found = fingers_.find(primary_); found != fingers_.end()) {
        return {feedback_t::kind_e::drag, found->second.last, found->second.down_time};
      }
    }
    return {};
  }

  std::optional<time_point> recognizer_t::next_deadline() const {
    if (!momentum_) {
      return std::nullopt;
    }
    return momentum_last_ + config_.frame;
  }
}  // namespace platf::macos_touch_gesture
