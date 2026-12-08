/**
 * @file src/platform/macos/quit_handler.h
 * @brief Routes the system's quit requests through Sunshine Enhanced's shutdown.
 */
#pragma once

namespace platf::quit_handler {
  /**
   * @brief Make quit requests to this process shut Sunshine Enhanced down the way Ctrl+C does.
   * @details Logging out, Activity Monitor, and a permission prompt's "Quit & Reopen" send a quit
   *          Apple Event, which AppKit handles by calling exit() unless the application delegate
   *          cancels it. This sets a delegate that raises SIGINT and cancels, when there is no
   *          delegate yet. The menu bar sets its own delegate, which does the same, so this matters
   *          when the menu bar is off, as it is while the native app runs SunshineEnhanced. Call it on the
   *          main thread, after the shared NSApplication exists.
   */
  void install();
}  // namespace platf::quit_handler
