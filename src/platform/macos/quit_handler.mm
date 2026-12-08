/**
 * @file src/platform/macos/quit_handler.mm
 * @brief Routes the system's quit requests through Sunshine Enhanced's shutdown.
 */
// standard includes
#include <csignal>

// platform includes
#import <AppKit/AppKit.h>

// local includes
#include "quit_handler.h"

/**
 * @brief The application delegate that turns quit requests into SIGINT.
 */
@interface SunshineEnhancedQuitHandler: NSObject <NSApplicationDelegate>
@end

@implementation SunshineEnhancedQuitHandler

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)sender {
  std::raise(SIGINT);
  return NSTerminateCancel;
}

@end

namespace platf::quit_handler {
  void install() {
    // NSApp keeps its delegate weakly.
    static SunshineEnhancedQuitHandler *handler = nil;
    if (NSApp == nil || NSApp.delegate != nil) {
      return;
    }
    if (handler == nil) {
      handler = [[SunshineEnhancedQuitHandler alloc] init];
    }
    NSApp.delegate = handler;
  }
}  // namespace platf::quit_handler
