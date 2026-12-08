import AppKit
import Observation
import SwiftUI

/// Runs work on the main thread's run loop rather than the main dispatch queue.
///
/// When the app delegate answers `.terminateLater`, AppKit waits for the reply in a nested run loop
/// on the main thread. If the quit began inside a block on the main dispatch queue (a signal
/// handler, a distributed notification, a main-actor task), that queue runs nothing else until the
/// block returns, so a reply sent through it never arrives and the app never quits. Run loop blocks
/// still run in the nested loop.
public enum MainRunLoop {
  /// Run a block on the main thread soon, from any thread.
  public static func perform(_ block: @escaping @MainActor @Sendable () -> Void) {
    // The usual modes, and the one AppKit waits in while quitting.
    let modes = [CFRunLoopMode.commonModes.rawValue, RunLoop.Mode.modalPanel.rawValue as CFString] as CFArray
    CFRunLoopPerformBlock(CFRunLoopGetMain(), modes) {
      MainActor.assumeIsolated(block)
    }
    CFRunLoopWakeUp(CFRunLoopGetMain())
  }

  /// Quit the app the normal way, asking the delegate first, from wherever the request came.
  @MainActor
  public static func terminate() {
    perform { NSApp.terminate(nil) }
  }
}

/// Opens the app's windows from outside SwiftUI views, such as the app delegate. SwiftUI only
/// hands out its window actions to views, so the menu bar icon, which exists from launch, passes
/// them in.
@MainActor
public final class WindowOpener {
  private var openMainAction: (() -> Void)?
  private var openSettingsAction: (() -> Void)?
  private var waiting: [WindowKind] = []

  /// A window the app has.
  public enum WindowKind: String, Sendable {
    case main, settings, auxiliary
  }

  public init() {}

  /// Take SwiftUI's actions, and open what was asked for before they arrived.
  public func install(openMain: @escaping () -> Void, openSettings: @escaping () -> Void) {
    openMainAction = openMain
    openSettingsAction = openSettings
    let queued = waiting
    waiting.removeAll()
    queued.forEach { open($0) }
  }

  /// Open a window and bring the app forward.
  public func open(_ kind: WindowKind) {
    let action = kind == .settings ? openSettingsAction : openMainAction
    guard let action else {
      waiting.append(kind)
      return
    }
    NSApplication.shared.activate()
    action()
  }
}

/// Shows the app in the Dock and the app switcher only while one of its windows is open. Without
/// windows it lives in the menu bar alone, as it did before it had windows.
@MainActor
public final class ActivationPolicyController {
  private var open: [WindowOpener.WindowKind: Int] = [:]
  private let apply: @MainActor (NSApplication.ActivationPolicy) -> Void

  /// - Parameter apply: Sets the policy; tests record it instead.
  public init(apply: @escaping @MainActor (NSApplication.ActivationPolicy) -> Void = { policy in
    NSApplication.shared.setActivationPolicy(policy)
    if policy == .regular {
      NSApplication.shared.activate()
    }
  }) {
    self.apply = apply
  }

  /// A window opened.
  public func windowOpened(_ kind: WindowOpener.WindowKind) {
    let wasEmpty = !hasOpenWindows
    open[kind, default: 0] += 1
    if wasEmpty {
      apply(.regular)
    }
  }

  /// A window closed.
  public func windowClosed(_ kind: WindowOpener.WindowKind) {
    guard let count = open[kind], count > 0 else {
      return
    }
    open[kind] = count == 1 ? nil : count - 1
    if !hasOpenWindows {
      apply(.accessory)
    }
  }

  /// Whether any window is open.
  public var hasOpenWindows: Bool {
    !open.isEmpty
  }

  /// The window another copy should bring back when this one hands over: Settings when it is
  /// open, since Open at Login is switched there, else the main window, else none.
  public var windowToRestore: WindowOpener.WindowKind? {
    if open[.settings] != nil {
      return .settings
    }
    return open[.main] != nil ? .main : nil
  }
}

extension View {
  /// Count this window for the Dock icon while it is open.
  public func countsAsWindow(_ kind: WindowOpener.WindowKind, in controller: ActivationPolicyController) -> some View {
    onAppear { controller.windowOpened(kind) }
      .onDisappear { controller.windowClosed(kind) }
  }
}
