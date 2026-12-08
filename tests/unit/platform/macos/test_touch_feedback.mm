/**
 * @file tests/unit/platform/macos/test_touch_feedback.mm
 * @brief Tests for the touch feedback overlay: what it draws for presses, drags, and lifts.
 */
// test includes
#include "../../../tests_common.h"

// standard includes
#include <chrono>

// platform includes
#import <AppKit/AppKit.h>

// local includes
#include <src/platform/macos/touch_feedback.h>

using namespace platf;
using feedback_t = macos_touch_gesture::feedback_t;
using kind_e = feedback_t::kind_e;
constexpr auto touch = macos_touch_feedback::cause_e::touch;
constexpr auto lift = macos_touch_feedback::cause_e::lift;

namespace {
  // Runs the main run loop, which draws the feedback, for a while.
  void drain(const double seconds = 0.05) {
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, false);
  }

  feedback_t feedback(const kind_e kind, const macos_touch_gesture::point_t point) {
    return {kind, point, std::chrono::steady_clock::now()};
  }
}  // namespace

// Runs first, before any test makes the AppKit session.
TEST(MacosTouchFeedback, DrawsNothingWithoutAnAppKitSession) {
  if (NSApp != nil) {
    GTEST_SKIP() << "An AppKit session already exists.";
  }
  macos_touch_feedback::show(feedback(kind_e::press, {200, 200}), {}, touch);
  drain();
  EXPECT_EQ(macos_touch_feedback::shown(), feedback_t {});
  EXPECT_FALSE(macos_touch_feedback::visible());
}

TEST(MacosTouchFeedback, ShowsAPressWhereTheFingerTouched) {
  [NSApplication sharedApplication];
  const auto press = feedback(kind_e::press, {200, 300});
  macos_touch_feedback::show(press, {}, touch);
  drain();
  EXPECT_EQ(macos_touch_feedback::shown(), press);
  EXPECT_TRUE(macos_touch_feedback::visible());

  macos_touch_feedback::show({}, {}, lift);
  drain(0.4);
}

TEST(MacosTouchFeedback, FollowsADrag) {
  [NSApplication sharedApplication];
  macos_touch_feedback::show(feedback(kind_e::press, {200, 300}), {}, touch);
  drain();
  const auto start = feedback(kind_e::drag, {240, 300});
  macos_touch_feedback::show(start, {}, touch);
  drain();
  EXPECT_EQ(macos_touch_feedback::shown(), start);
  auto moved = start;
  moved.point = {300, 320};
  macos_touch_feedback::show(moved, {}, touch);
  drain();
  EXPECT_EQ(macos_touch_feedback::shown(), moved);
  EXPECT_TRUE(macos_touch_feedback::visible());

  macos_touch_feedback::show({}, {}, lift);
  drain(0.4);
}

TEST(MacosTouchFeedback, DrawsOnlyTheLatestFeedback) {
  [NSApplication sharedApplication];
  macos_touch_feedback::show(feedback(kind_e::press, {200, 300}), {}, touch);
  const auto drag = feedback(kind_e::drag, {260, 300});
  macos_touch_feedback::show(drag, {}, touch);
  drain();
  EXPECT_EQ(macos_touch_feedback::shown(), drag);

  macos_touch_feedback::show({}, {}, lift);
  drain(0.4);
}

TEST(MacosTouchFeedback, FadesOutAfterTheFingerLifts) {
  [NSApplication sharedApplication];
  macos_touch_feedback::show(feedback(kind_e::press, {200, 300}), {}, touch);
  drain();
  macos_touch_feedback::show({}, {}, lift);
  drain(0.4);
  EXPECT_EQ(macos_touch_feedback::shown(), feedback_t {});
  EXPECT_FALSE(macos_touch_feedback::visible());
}

TEST(MacosTouchFeedback, ATouchDuringTheFadeShowsAgain) {
  [NSApplication sharedApplication];
  macos_touch_feedback::show(feedback(kind_e::press, {200, 300}), {}, touch);
  drain();
  macos_touch_feedback::show({}, {}, lift);
  drain(0.02);
  const auto press = feedback(kind_e::press, {220, 300});
  macos_touch_feedback::show(press, {}, touch);
  drain(0.4);  // Past when the fade would have hidden the window.
  EXPECT_EQ(macos_touch_feedback::shown(), press);
  EXPECT_TRUE(macos_touch_feedback::visible());

  macos_touch_feedback::show({}, {}, lift);
  drain(0.4);
}

TEST(MacosTouchFeedback, ALiftWithNothingShownChangesNothing) {
  [NSApplication sharedApplication];
  macos_touch_feedback::show({}, {}, lift);
  drain();
  EXPECT_EQ(macos_touch_feedback::shown(), feedback_t {});
  EXPECT_FALSE(macos_touch_feedback::visible());
}

TEST(MacosTouchFeedback, ASwipeHidesItAtOnce) {
  [NSApplication sharedApplication];
  macos_touch_feedback::show(feedback(kind_e::press, {200, 300}), {}, touch);
  drain();
  macos_touch_feedback::show({}, {}, touch);
  drain(0.01);
  EXPECT_EQ(macos_touch_feedback::shown(), feedback_t {});
  EXPECT_FALSE(macos_touch_feedback::visible());
}

TEST(MacosTouchFeedback, AQuickTapFlashesAsItLifts) {
  [NSApplication sharedApplication];
  macos_touch_feedback::show(feedback(kind_e::press, {200, 300}), {}, touch);
  drain(0.02);
  macos_touch_feedback::show({}, {}, lift);
  drain(0.1);
  EXPECT_TRUE(macos_touch_feedback::visible());  // Still flashing.
  drain(0.3);
  EXPECT_FALSE(macos_touch_feedback::visible());
}

TEST(MacosTouchFeedback, ALongerPressFadesAfterItLifts) {
  [NSApplication sharedApplication];
  macos_touch_feedback::show(feedback(kind_e::press, {200, 300}), {}, touch);
  drain(0.3);
  macos_touch_feedback::show({}, {}, lift);
  drain(0.05);
  EXPECT_TRUE(macos_touch_feedback::visible());  // Still fading.
  drain(0.3);
  EXPECT_FALSE(macos_touch_feedback::visible());
}
