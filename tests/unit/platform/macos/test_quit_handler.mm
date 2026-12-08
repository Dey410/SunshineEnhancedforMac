/**
 * @file tests/unit/platform/macos/test_quit_handler.mm
 * @brief Tests that quit requests reach Sunshine Enhanced's shutdown instead of AppKit's exit().
 */
// test includes
#include "../../../tests_common.h"

// standard includes
#include <atomic>
#include <csignal>

// platform includes
#import <AppKit/AppKit.h>

// local includes
#include <src/platform/macos/quit_handler.h>

namespace {
  std::atomic<int> interrupts = 0;

  /**
   * @brief Count SIGINT instead of ending the test process.
   * @param signal The signal number.
   */
  void count_interrupt(int signal) {
    if (signal == SIGINT) {
      ++interrupts;
    }
  }
}  // namespace

// Runs first, before any test makes the shared application.
TEST(MacosQuitHandler, DoesNothingWithoutAnApplication) {
  if (NSApp != nil) {
    GTEST_SKIP() << "An AppKit session already exists.";
  }
  platf::quit_handler::install();
  EXPECT_EQ(NSApp, nil);
}

TEST(MacosQuitHandler, QuitRequestRaisesSigintAndIsCancelled) {
  [NSApplication sharedApplication];
  NSApp.delegate = nil;
  platf::quit_handler::install();
  ASSERT_NE(NSApp.delegate, nil);
  ASSERT_TRUE([NSApp.delegate respondsToSelector:@selector(applicationShouldTerminate:)]);

  auto previous = std::signal(SIGINT, count_interrupt);
  interrupts = 0;
  EXPECT_EQ([NSApp.delegate applicationShouldTerminate:NSApp], NSTerminateCancel);
  std::signal(SIGINT, previous);
  EXPECT_EQ(interrupts, 1);

  // A second install keeps the same handler.
  id installed = NSApp.delegate;
  platf::quit_handler::install();
  EXPECT_EQ(NSApp.delegate, installed);
}

TEST(MacosQuitHandler, KeepsAnExistingDelegate) {
  [NSApplication sharedApplication];
  NSObject<NSApplicationDelegate> *existing = (NSObject<NSApplicationDelegate> *) [[NSObject alloc] init];
  NSApp.delegate = existing;
  platf::quit_handler::install();
  EXPECT_EQ(NSApp.delegate, existing);
  NSApp.delegate = nil;
}
