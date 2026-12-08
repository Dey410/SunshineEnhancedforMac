/**
 * @file tests/unit/platform/macos/test_touch_gesture.cpp
 * @brief Tests for the emulated touch gestures: taps, scrolls with momentum, drags, long presses,
 *        pinches, rotations, and system swipes.
 */
// test includes
#include "../../../tests_common.h"

// standard includes
#include <cmath>
#include <ostream>
#include <vector>

// local includes
#include <src/platform/macos/touch_gesture.h>

using namespace platf::macos_touch_gesture;
using kind_e = action_t::kind_e;
using namespace std::literals;

namespace platf::macos_touch_gesture {
  // Prints an action readably when an expectation fails.
  void PrintTo(const action_t &action, std::ostream *os) {
    *os << "{kind " << static_cast<int>(action.kind) << ", phase " << static_cast<int>(action.phase) << ", point (" << action.point.x << ", " << action.point.y
        << "), delta (" << action.delta.x << ", " << action.delta.y << "), button " << static_cast<int>(action.button) << ", clicks " << action.clicks
        << ", value " << action.value << ", velocity " << action.velocity << "}";
  }

  // Prints feedback readably when an expectation fails.
  void PrintTo(const feedback_t &feedback, std::ostream *os) {
    *os << "{kind " << static_cast<int>(feedback.kind) << ", point (" << feedback.point.x << ", " << feedback.point.y << "), since "
        << std::chrono::duration_cast<std::chrono::milliseconds>(feedback.since.time_since_epoch()).count() << " ms}";
  }
}  // namespace platf::macos_touch_gesture

namespace {
  const time_point t0 {};

  time_point at(const int ms) {
    return t0 + std::chrono::milliseconds(ms);
  }

  std::vector<kind_e> kinds(const std::vector<action_t> &actions) {
    std::vector<kind_e> result;
    for (const auto &action : actions) {
      result.push_back(action.kind);
    }
    return result;
  }

  action_t button(const kind_e kind, const point_t point, const button_e which = button_e::left, const int clicks = 1) {
    action_t action;
    action.kind = kind;
    action.point = point;
    action.button = which;
    action.clicks = clicks;
    return action;
  }

  action_t scroll(const kind_e kind, const phase_e phase, const point_t delta = {}) {
    action_t action;
    action.kind = kind;
    action.phase = phase;
    action.delta = delta;
    return action;
  }

  // Taps once at point, starting at ms.
  std::vector<action_t> tap(recognizer_t &recognizer, const point_t point, const int ms) {
    recognizer.down(1, point, at(ms));
    return recognizer.up(1, point, at(ms + 50));
  }

  // Ticks every frame until nothing is left to do, collecting what the ticks post.
  std::vector<action_t> run_ticks(recognizer_t &recognizer, int ms, const int limit_ms = 10000) {
    std::vector<action_t> actions;
    while (const auto deadline = recognizer.next_deadline()) {
      ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(*deadline - t0).count());
      if (ms > limit_ms) {
        break;
      }
      const auto ticked = recognizer.tick(*deadline);
      actions.insert(actions.end(), ticked.begin(), ticked.end());
    }
    return actions;
  }
}  // namespace

TEST(MacosTouchGestureTap, MovesThePointerAndClicksWhereTheFingerTouched) {
  recognizer_t recognizer;
  EXPECT_EQ(recognizer.down(1, {100, 100}, at(0)), std::vector<action_t> {button(kind_e::move, {100, 100})});
  EXPECT_EQ(recognizer.up(1, {103, 101}, at(80)), (std::vector<action_t> {button(kind_e::button_down, {100, 100}), button(kind_e::button_up, {100, 100})}));
  EXPECT_EQ(recognizer.fingers(), 0u);
}

TEST(MacosTouchGestureTap, TapsInARowDoubleAndTripleClick) {
  recognizer_t recognizer;
  EXPECT_EQ(tap(recognizer, {100, 100}, 0)[0].clicks, 1);
  EXPECT_EQ(tap(recognizer, {104, 102}, 200)[0].clicks, 2);
  EXPECT_EQ(tap(recognizer, {98, 103}, 400)[0].clicks, 3);
}

TEST(MacosTouchGestureTap, SlowOrDistantTapsStartOver) {
  recognizer_t recognizer;
  tap(recognizer, {100, 100}, 0);
  EXPECT_EQ(tap(recognizer, {100, 100}, 1000)[0].clicks, 1);
  EXPECT_EQ(tap(recognizer, {200, 100}, 1200)[0].clicks, 1);
}

TEST(MacosTouchGestureScroll, MovingRightAwayScrollsAndKeepsTheContentUnderTheFinger) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  EXPECT_TRUE(recognizer.move(1, {100, 105}, at(10)).empty());  // Within the slop.
  EXPECT_EQ(recognizer.move(1, {100, 115}, at(20)), std::vector<action_t> {scroll(kind_e::scroll, phase_e::began, {0, 15})});
  EXPECT_EQ(recognizer.move(1, {100, 125}, at(30)), std::vector<action_t> {scroll(kind_e::scroll, phase_e::changed, {0, 10})});
}

TEST(MacosTouchGestureScroll, AFlickKeepsScrollingAndSlowsToAStop) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 500}, at(0));
  recognizer.move(1, {100, 470}, at(16));
  recognizer.move(1, {100, 440}, at(32));
  const auto lifted = recognizer.up(1, {100, 410}, at(40));
  ASSERT_EQ(kinds(lifted), (std::vector<kind_e> {kind_e::scroll, kind_e::momentum}));
  EXPECT_EQ(lifted[0].phase, phase_e::ended);
  EXPECT_EQ(lifted[1].phase, phase_e::began);
  EXPECT_LT(lifted[1].delta.y, 0);  // The content keeps moving up with the finger.

  const auto momentum = run_ticks(recognizer, 40);
  ASSERT_GE(momentum.size(), 10u);
  double previous = std::abs(lifted[1].delta.y);
  for (std::size_t i = 0; i + 1 < momentum.size(); ++i) {
    EXPECT_EQ(momentum[i].kind, kind_e::momentum);
    EXPECT_EQ(momentum[i].phase, phase_e::changed);
    EXPECT_LE(std::abs(momentum[i].delta.y), previous + 1e-9);
    previous = std::abs(momentum[i].delta.y);
  }
  EXPECT_EQ(momentum.back(), scroll(kind_e::momentum, phase_e::ended));
  EXPECT_FALSE(recognizer.next_deadline());
}

TEST(MacosTouchGestureScroll, StoppingBeforeLiftingHasNoMomentum) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 500}, at(0));
  recognizer.move(1, {100, 450}, at(16));
  recognizer.move(1, {100, 400}, at(32));
  EXPECT_EQ(recognizer.up(1, {100, 400}, at(200)), std::vector<action_t> {scroll(kind_e::scroll, phase_e::ended)});
  EXPECT_FALSE(recognizer.next_deadline());
}

TEST(MacosTouchGestureScroll, TouchingAgainStopsMomentum) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 500}, at(0));
  recognizer.move(1, {100, 450}, at(16));
  recognizer.up(1, {100, 400}, at(32));
  recognizer.tick(at(56));
  EXPECT_EQ(recognizer.down(2, {300, 300}, at(60)), (std::vector<action_t> {scroll(kind_e::momentum, phase_e::ended), button(kind_e::move, {300, 300})}));
}

TEST(MacosTouchGestureScroll, CancellingAScrollEndsItWithoutMomentum) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 500}, at(0));
  recognizer.move(1, {100, 450}, at(16));
  EXPECT_EQ(recognizer.cancel(1, at(20)), std::vector<action_t> {scroll(kind_e::scroll, phase_e::cancelled)});
  EXPECT_FALSE(recognizer.next_deadline());
  EXPECT_EQ(recognizer.fingers(), 0u);
}

TEST(MacosTouchGestureDrag, HoldingStillThenMovingDragsFromWhereTheFingerTouched) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  EXPECT_EQ(recognizer.move(1, {130, 100}, at(400)), (std::vector<action_t> {button(kind_e::button_down, {100, 100}), button(kind_e::button_drag, {130, 100})}));
  EXPECT_EQ(recognizer.move(1, {160, 100}, at(420)), std::vector<action_t> {button(kind_e::button_drag, {160, 100})});
  EXPECT_EQ(recognizer.up(1, {170, 100}, at(440)), std::vector<action_t> {button(kind_e::button_up, {170, 100})});
}

TEST(MacosTouchGestureDrag, DragTargetsDragRightAway) {
  recognizer_t recognizer({}, [](point_t point) {
    return point.y < 30 ? target_e::drag : target_e::scroll;
  });
  recognizer.down(1, {100, 10}, at(0));
  EXPECT_EQ(kinds(recognizer.move(1, {150, 10}, at(20))), (std::vector<kind_e> {kind_e::button_down, kind_e::button_drag}));
  recognizer.up(1, {150, 10}, at(40));

  recognizer.down(1, {100, 300}, at(1000));
  EXPECT_EQ(kinds(recognizer.move(1, {150, 300}, at(1020))), std::vector<kind_e> {kind_e::scroll});
}

TEST(MacosTouchGestureDrag, MovingSidewaysInTextOrAListDragsRightAway) {
  recognizer_t recognizer({}, [](point_t) {
    return target_e::scroll_vertical;
  });
  recognizer.down(1, {100, 100}, at(0));
  EXPECT_EQ(recognizer.move(1, {130, 110}, at(20)), (std::vector<action_t> {button(kind_e::button_down, {100, 100}), button(kind_e::button_drag, {130, 110})}));
  EXPECT_EQ(recognizer.up(1, {150, 110}, at(40)), std::vector<action_t> {button(kind_e::button_up, {150, 110})});
}

TEST(MacosTouchGestureDrag, MovingUpOrDownInTextOrAListScrolls) {
  recognizer_t recognizer({}, [](point_t) {
    return target_e::scroll_vertical;
  });
  recognizer.down(1, {100, 100}, at(0));
  EXPECT_EQ(kinds(recognizer.move(1, {110, 130}, at(20))), std::vector<kind_e> {kind_e::scroll});
  recognizer.up(1, {110, 130}, at(40));

  // Exactly diagonal isn't sideways.
  recognizer.down(1, {100, 100}, at(2000));
  EXPECT_EQ(kinds(recognizer.move(1, {120, 120}, at(2020))), std::vector<kind_e> {kind_e::scroll});
}

TEST(MacosTouchGestureDrag, MovingSidewaysInContentThatPansScrolls) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  EXPECT_EQ(kinds(recognizer.move(1, {130, 100}, at(20))), std::vector<kind_e> {kind_e::scroll});
}

TEST(MacosTouchGestureDrag, ExtraFingersDontInterruptADrag) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  recognizer.move(1, {130, 100}, at(400));
  EXPECT_TRUE(recognizer.down(2, {300, 300}, at(410)).empty());
  EXPECT_TRUE(recognizer.move(2, {350, 300}, at(420)).empty());
  EXPECT_TRUE(recognizer.up(2, {350, 300}, at(430)).empty());
  EXPECT_EQ(recognizer.move(1, {140, 100}, at(440)), std::vector<action_t> {button(kind_e::button_drag, {140, 100})});
}

TEST(MacosTouchGestureDrag, CancellingReleasesTheButton) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  recognizer.move(1, {130, 100}, at(400));
  EXPECT_EQ(recognizer.cancel(1, at(410)), std::vector<action_t> {button(kind_e::button_up, {130, 100})});
}

TEST(MacosTouchGestureDrag, TapThenTouchAndMoveDragsWithTheNextClickCount) {
  recognizer_t recognizer;
  tap(recognizer, {100, 100}, 0);
  recognizer.down(1, {102, 100}, at(200));
  EXPECT_EQ(recognizer.move(1, {150, 100}, at(220)), (std::vector<action_t> {button(kind_e::button_down, {102, 100}, button_e::left, 2), button(kind_e::button_drag, {150, 100}, button_e::left, 2)}));
  EXPECT_EQ(recognizer.up(1, {150, 100}, at(240)), std::vector<action_t> {button(kind_e::button_up, {150, 100}, button_e::left, 2)});
}

TEST(MacosTouchGestureLongPress, HoldingStillSendsNothingUntilTheFingerLifts) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  EXPECT_FALSE(recognizer.next_deadline());
  EXPECT_TRUE(recognizer.tick(at(700)).empty());
  EXPECT_TRUE(recognizer.move(1, {105, 100}, at(800)).empty());
}

TEST(MacosTouchGestureLongPress, LiftingWithoutMovingRightClicksWhereTheFingerTouched) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  EXPECT_EQ(recognizer.up(1, {104, 100}, at(700)), (std::vector<action_t> {button(kind_e::button_down, {100, 100}, button_e::right), button(kind_e::button_up, {100, 100}, button_e::right)}));
}

TEST(MacosTouchGestureLongPress, MovingAfterAnyHoldDragsWithTheLeftButton) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  EXPECT_TRUE(recognizer.tick(at(1500)).empty());
  EXPECT_EQ(recognizer.move(1, {160, 140}, at(1600)), (std::vector<action_t> {button(kind_e::button_down, {100, 100}), button(kind_e::button_drag, {160, 140})}));
  EXPECT_EQ(recognizer.move(1, {300, 200}, at(1700)), std::vector<action_t> {button(kind_e::button_drag, {300, 200})});
  EXPECT_EQ(recognizer.up(1, {300, 200}, at(1800)), std::vector<action_t> {button(kind_e::button_up, {300, 200})});
}

TEST(MacosTouchGestureFeedback, PressStagesFollowTheHoldTimes) {
  const config_t config;
  EXPECT_EQ(press_stage(config, 0ms), press_stage_e::filling);
  EXPECT_EQ(press_stage(config, 299ms), press_stage_e::filling);
  EXPECT_EQ(press_stage(config, 300ms), press_stage_e::drag_ready);
  EXPECT_EQ(press_stage(config, 599ms), press_stage_e::drag_ready);
  EXPECT_EQ(press_stage(config, 600ms), press_stage_e::menu_ready);
}

TEST(MacosTouchGestureFeedback, AStillFingerShowsAPressWhereItTouched) {
  recognizer_t recognizer;
  EXPECT_EQ(recognizer.feedback(), feedback_t {});
  recognizer.down(1, {100, 100}, at(10));
  const feedback_t press {feedback_t::kind_e::press, {100, 100}, at(10)};
  EXPECT_EQ(recognizer.feedback(), press);
  recognizer.move(1, {104, 100}, at(200));
  EXPECT_EQ(recognizer.feedback(), press);  // Within the slop, it's still a press.
  recognizer.up(1, {104, 100}, at(250));
  EXPECT_EQ(recognizer.feedback(), feedback_t {});
}

TEST(MacosTouchGestureFeedback, ADragShowsWhereTheFingerIsNow) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  recognizer.move(1, {130, 100}, at(400));
  EXPECT_EQ(recognizer.feedback(), (feedback_t {feedback_t::kind_e::drag, {130, 100}, at(0)}));
  recognizer.move(1, {160, 120}, at(420));
  EXPECT_EQ(recognizer.feedback(), (feedback_t {feedback_t::kind_e::drag, {160, 120}, at(0)}));
  recognizer.up(1, {160, 120}, at(440));
  EXPECT_EQ(recognizer.feedback(), feedback_t {});
}

TEST(MacosTouchGestureFeedback, ScrollsAndSeveralFingersShowNothing) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  recognizer.move(1, {100, 150}, at(20));
  EXPECT_EQ(recognizer.feedback(), feedback_t {});
  recognizer.up(1, {100, 150}, at(40));

  recognizer.down(1, {100, 100}, at(1000));
  recognizer.down(2, {200, 100}, at(1010));
  EXPECT_EQ(recognizer.feedback(), feedback_t {});
  recognizer.up(2, {200, 100}, at(1500));
  EXPECT_EQ(recognizer.feedback(), feedback_t {});  // One finger is left, but the gesture had two.
}

TEST(MacosTouchGestureFeedback, TheConfigIsTheOneGiven) {
  config_t config;
  config.drag_hold = 250ms;
  const recognizer_t recognizer {config};
  EXPECT_EQ(recognizer.config().drag_hold, 250ms);
}

TEST(MacosTouchGestureTwoFingers, ATapRightClicksBetweenTheFingers) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  EXPECT_EQ(recognizer.down(2, {200, 100}, at(20)), (std::vector<action_t> {button(kind_e::move, {150, 100}), scroll(kind_e::scroll, phase_e::may_begin)}));
  EXPECT_FALSE(recognizer.next_deadline());
  EXPECT_EQ(recognizer.up(1, {100, 100}, at(120)), (std::vector<action_t> {scroll(kind_e::scroll, phase_e::cancelled), button(kind_e::button_down, {150, 100}, button_e::right), button(kind_e::button_up, {150, 100}, button_e::right)}));
  EXPECT_TRUE(recognizer.up(2, {200, 100}, at(130)).empty());
}

TEST(MacosTouchGestureTwoFingers, ASlowTapDoesNothing) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  recognizer.down(2, {200, 100}, at(20));
  EXPECT_EQ(recognizer.up(1, {100, 100}, at(800)), std::vector<action_t> {scroll(kind_e::scroll, phase_e::cancelled)});
}

TEST(MacosTouchGestureTwoFingers, MovingTogetherScrollsByTheirAverage) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  recognizer.down(2, {200, 100}, at(10));
  EXPECT_TRUE(recognizer.move(1, {100, 120}, at(20)).empty());  // The fingers' center moved 10.
  EXPECT_EQ(recognizer.move(2, {200, 120}, at(21)), std::vector<action_t> {scroll(kind_e::scroll, phase_e::began, {0, 20})});
  EXPECT_EQ(recognizer.move(1, {100, 130}, at(30)), std::vector<action_t> {scroll(kind_e::scroll, phase_e::changed, {0, 5})});
  EXPECT_EQ(kinds(recognizer.up(1, {100, 130}, at(200))), std::vector<kind_e> {kind_e::scroll});
  EXPECT_TRUE(recognizer.up(2, {200, 120}, at(210)).empty());
}

TEST(MacosTouchGestureTwoFingers, ASecondFingerEndsAOneFingerScroll) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  recognizer.move(1, {100, 130}, at(20));
  EXPECT_EQ(recognizer.down(2, {200, 130}, at(30)), (std::vector<action_t> {scroll(kind_e::scroll, phase_e::ended), button(kind_e::move, {150, 130}), scroll(kind_e::scroll, phase_e::may_begin)}));
  // Lifting soon after isn't a two-finger tap, since the gesture was already scrolling.
  EXPECT_EQ(recognizer.up(2, {200, 130}, at(60)), std::vector<action_t> {scroll(kind_e::scroll, phase_e::cancelled)});
}

TEST(MacosTouchGesturePinch, SpreadingMagnifiesByTheRatioOfTheSpread) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  recognizer.down(2, {200, 100}, at(10));
  const auto began = recognizer.move(2, {250, 100}, at(20));
  ASSERT_EQ(kinds(began), (std::vector<kind_e> {kind_e::scroll, kind_e::magnify}));
  EXPECT_EQ(began[0].phase, phase_e::cancelled);
  EXPECT_EQ(began[1].phase, phase_e::began);
  EXPECT_EQ(began[1].point, (point_t {150, 100}));
  EXPECT_DOUBLE_EQ(began[1].value, 0.5);

  const auto changed = recognizer.move(1, {50, 100}, at(30));
  ASSERT_EQ(kinds(changed), std::vector<kind_e> {kind_e::magnify});
  EXPECT_DOUBLE_EQ((1 + began[1].value) * (1 + changed[0].value), 2.0);  // 200 apart, from 100.

  const auto ended = recognizer.up(1, {50, 100}, at(40));
  ASSERT_EQ(kinds(ended), std::vector<kind_e> {kind_e::magnify});
  EXPECT_EQ(ended[0].phase, phase_e::ended);
}

TEST(MacosTouchGesturePinch, TurningRotatesWithCounterClockwisePositive) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  recognizer.down(2, {200, 100}, at(10));
  // Turn 30 degrees clockwise on screen around the center (150, 100).
  const double c = 50 * std::cos(30 * M_PI / 180);
  const double s = 50 * std::sin(30 * M_PI / 180);
  auto actions = recognizer.move(2, {150 + c, 100 + s}, at(20));
  const auto more = recognizer.move(1, {150 - c, 100 - s}, at(30));
  actions.insert(actions.end(), more.begin(), more.end());

  double rotation = 0;
  bool began = false;
  for (const auto &action : actions) {
    EXPECT_NE(action.kind, kind_e::magnify);
    if (action.kind == kind_e::rotate) {
      began = began || action.phase == phase_e::began;
      rotation += action.value;
    }
  }
  EXPECT_TRUE(began);
  EXPECT_NEAR(rotation, -30, 1e-9);

  const auto ended = recognizer.cancel(2, at(40));
  ASSERT_EQ(kinds(ended), std::vector<kind_e> {kind_e::rotate});
  EXPECT_EQ(ended[0].phase, phase_e::cancelled);
}

TEST(MacosTouchGesturePinch, OneFingerHoldingStillWhileTheOtherMovesIsAPinch) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  recognizer.down(2, {200, 100}, at(10));
  EXPECT_TRUE(recognizer.move(2, {207, 100}, at(20)).empty());
  EXPECT_TRUE(recognizer.move(2, {214, 100}, at(28)).empty());  // Past the slop, but finger 1 may still report.
  const auto began = recognizer.move(2, {221, 100}, at(36));
  ASSERT_EQ(kinds(began), (std::vector<kind_e> {kind_e::scroll, kind_e::magnify}));
  EXPECT_EQ(began[1].phase, phase_e::began);
  EXPECT_DOUBLE_EQ(began[1].value, 0.21);
}

TEST(MacosTouchGesturePinch, FingersMovingApartAfterBothReportPinch) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  recognizer.down(2, {200, 100}, at(10));
  EXPECT_TRUE(recognizer.move(2, {215, 100}, at(20)).empty());
  EXPECT_EQ(kinds(recognizer.move(1, {85, 100}, at(21))), (std::vector<kind_e> {kind_e::scroll, kind_e::magnify}));
}

TEST(MacosTouchGesturePinch, ExtraFingersAreIgnored) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  recognizer.down(2, {200, 100}, at(10));
  recognizer.move(2, {250, 100}, at(20));
  EXPECT_TRUE(recognizer.down(3, {400, 400}, at(30)).empty());
  EXPECT_TRUE(recognizer.move(3, {450, 400}, at(40)).empty());
  EXPECT_TRUE(recognizer.up(3, {450, 400}, at(50)).empty());
  EXPECT_EQ(kinds(recognizer.move(2, {260, 100}, at(60))), std::vector<kind_e> {kind_e::magnify});
}

TEST(MacosTouchGestureSwipe, ThreeFingersMovingLeftSwipeHorizontally) {
  recognizer_t recognizer;
  recognizer.down(1, {300, 300}, at(0));
  recognizer.down(2, {400, 300}, at(5));
  EXPECT_EQ(recognizer.down(3, {500, 300}, at(10)), std::vector<action_t> {scroll(kind_e::scroll, phase_e::cancelled)});
  EXPECT_TRUE(recognizer.move(1, {240, 300}, at(20)).empty());  // The center moved 20.
  const auto began = recognizer.move(2, {340, 300}, at(21));
  ASSERT_EQ(kinds(began), std::vector<kind_e> {kind_e::swipe});
  EXPECT_EQ(began[0].phase, phase_e::began);
  EXPECT_EQ(began[0].motion, swipe_motion_e::horizontal);
  EXPECT_DOUBLE_EQ(began[0].value, 40.0 / 600);

  const auto changed = recognizer.move(3, {440, 300}, at(22));
  ASSERT_EQ(kinds(changed), std::vector<kind_e> {kind_e::swipe});
  EXPECT_DOUBLE_EQ(changed[0].value, 60.0 / 600);

  const auto ended = recognizer.up(1, {240, 300}, at(30));
  ASSERT_EQ(kinds(ended), std::vector<kind_e> {kind_e::swipe});
  EXPECT_EQ(ended[0].phase, phase_e::ended);
  EXPECT_GT(ended[0].velocity, 0);
}

TEST(MacosTouchGestureSwipe, ThreeFingersMovingUpSwipeVertically) {
  recognizer_t recognizer;
  recognizer.down(1, {300, 300}, at(0));
  recognizer.down(2, {400, 300}, at(5));
  recognizer.down(3, {500, 300}, at(10));
  recognizer.move(1, {300, 200}, at(20));
  const auto began = recognizer.move(2, {400, 250}, at(21));
  ASSERT_EQ(kinds(began), std::vector<kind_e> {kind_e::swipe});
  EXPECT_EQ(began[0].motion, swipe_motion_e::vertical);
  EXPECT_GT(began[0].value, 0);
  EXPECT_EQ(recognizer.cancel_all(at(30))[0].phase, phase_e::cancelled);
}

TEST(MacosTouchGestureCancel, CancelAllStopsMomentumAndForgetsFingers) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 500}, at(0));
  recognizer.move(1, {100, 450}, at(16));
  recognizer.up(1, {100, 400}, at(32));
  recognizer.down(2, {100, 100}, at(40));
  EXPECT_TRUE(recognizer.cancel_all(at(50)).empty());  // The new finger already stopped the momentum.
  EXPECT_EQ(recognizer.fingers(), 0u);

  recognizer.down(1, {100, 500}, at(100));
  recognizer.move(1, {100, 450}, at(116));
  recognizer.up(1, {100, 400}, at(132));
  EXPECT_EQ(recognizer.cancel_all(at(140)), std::vector<action_t> {scroll(kind_e::momentum, phase_e::ended)});
}

TEST(MacosTouchGestureCancel, UnknownFingersAreIgnored) {
  recognizer_t recognizer;
  EXPECT_TRUE(recognizer.move(7, {1, 1}, at(0)).empty());
  EXPECT_TRUE(recognizer.up(7, {1, 1}, at(0)).empty());
  EXPECT_TRUE(recognizer.cancel(7, at(0)).empty());
  EXPECT_TRUE(recognizer.cancel_all(at(0)).empty());
}

TEST(MacosTouchGestureCancel, ARepeatedDownIsAMove) {
  recognizer_t recognizer;
  recognizer.down(1, {100, 100}, at(0));
  EXPECT_EQ(recognizer.down(1, {100, 130}, at(20)), std::vector<action_t> {scroll(kind_e::scroll, phase_e::began, {0, 30})});
}
