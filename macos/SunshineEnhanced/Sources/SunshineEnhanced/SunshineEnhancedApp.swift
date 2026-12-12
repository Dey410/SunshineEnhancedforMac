import AppKit
import AppUI
import SwiftUI

/// Sunshine Enhanced for Mac: the main window, Settings and the menu bar, over the service it runs.
@main
struct SunshineEnhancedApp: App {
  @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate
  @AppStorage("showInMenuBar") private var showInMenuBar = true

  init() {
    // Before any window or string exists, so the whole app speaks the service's language.
    AppLanguage.applyServiceLocale()
  }

  var body: some Scene {
    Window(Text(verbatim: "Sunshine Enhanced for Mac"), id: MainWindowID.value) {
      MainWindowView(model: delegate.model, loginItem: delegate.loginItem)
        .countsAsWindow(.main, in: delegate.windows)
    }
    .defaultSize(width: 1024, height: 720)
    .defaultLaunchBehavior(.suppressed)
    .restorationBehavior(.disabled)
    .commands {
      CommandGroup(replacing: .appInfo) {
        Button("About Sunshine Enhanced for Mac") {
          let credits = NSAttributedString(
            string: String(localized: "Based on Sunshine and Apollo."),
            attributes: [
              .font: NSFont.systemFont(ofSize: NSFont.smallSystemFontSize),
              .foregroundColor: NSColor.secondaryLabelColor,
            ]
          )
          NSApp.orderFrontStandardAboutPanel(options: [
            .applicationName: "Sunshine Enhanced for Mac",
            .credits: credits,
          ])
        }
      }
      CommandGroup(replacing: .newItem) {}
      CommandMenu(String(localized: "Navigate")) {
        Button("Home") { delegate.model.selectedPage = .home }
          .keyboardShortcut("1", modifiers: .command)
        Button("Displays") { delegate.model.selectedPage = .displays }
          .keyboardShortcut("2", modifiers: .command)
        Button("Apps") { delegate.model.selectedPage = .apps }
          .keyboardShortcut("3", modifiers: .command)
        Button("Devices") { delegate.model.selectedPage = .devices }
          .keyboardShortcut("4", modifiers: .command)
        Button("Tools") { delegate.model.selectedPage = .logs }
          .keyboardShortcut("5", modifiers: .command)
      }
      CommandGroup(after: .help) {
        Button("Setup Guide…") {
          delegate.opener.open(.main)
          delegate.model.onboardingPresented = true
        }
      }
    }

    Settings {
      SettingsView(model: delegate.model, loginItem: delegate.loginItem)
        .countsAsWindow(.settings, in: delegate.windows)
    }

    Window("Latency Test Clock", id: ToolboxWindowID.latencyClock) {
      LatencyClockWindow()
        .countsAsWindow(.auxiliary, in: delegate.windows)
    }
    .defaultSize(width: 600, height: 300)
    .defaultLaunchBehavior(.suppressed)
    .restorationBehavior(.disabled)

    Window("Touch & Apple Pencil Pad", id: ToolboxWindowID.touchPad) {
      TouchPencilTestWindow()
        .countsAsWindow(.auxiliary, in: delegate.windows)
    }
    .defaultSize(width: 640, height: 480)
    .defaultLaunchBehavior(.suppressed)
    .restorationBehavior(.disabled)

    Window("Frame Pacing & A/V Sync", id: ToolboxWindowID.framePacing) {
      FramePacingTestWindow()
        .countsAsWindow(.auxiliary, in: delegate.windows)
    }
    .defaultSize(width: 580, height: 290)
    .defaultLaunchBehavior(.suppressed)
    .restorationBehavior(.disabled)

    MenuBarExtra(isInserted: $showInMenuBar) {
      MenuBarPanel(model: delegate.model, opener: delegate.opener)
    } label: {
      MenuBarLabel(model: delegate.model, opener: delegate.opener)
    }
    .menuBarExtraStyle(.window)
  }
}
