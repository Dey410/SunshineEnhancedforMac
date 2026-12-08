import AppKit
import HostKit

/// Talks to other running copies of the app, so only one runs the service. Copies send each
/// other distributed notifications whose object is the receiver's process ID.
@MainActor
public final class InstanceCoordinator {
  /// What a copy asks another to do.
  public enum Request: String, Sendable {
    /// Quit, stopping the service. The asker runs it next.
    case quit
    /// Bring up a window.
    case show
  }

  /// The key in a request's user info that names the asker.
  public nonisolated static let senderKey = "sender"
  /// The key in a show request's user info that names the window.
  public nonisolated static let windowKey = "window"

  private let bundleIdentifier: String
  private let executableName: String
  private let center = DistributedNotificationCenter.default()
  private var observers: [NSObjectProtocol] = []

  /// Called when another copy asks this one to quit; the argument is the asker.
  public var onQuitRequest: ((pid_t) -> Void)?
  /// Called when another copy asks this one to show a window.
  public var onShowRequest: ((WindowOpener.WindowKind) -> Void)?

  /// - Parameters:
  ///   - bundleIdentifier: The app's bundle identifier, which is also the login agent's label.
  ///   - executableName: The app's own executable. The service runs from the same bundle under
  ///     another name, so it is told apart by this.
  public init(bundleIdentifier: String, executableName: String) {
    self.bundleIdentifier = bundleIdentifier
    self.executableName = executableName
  }

  /// The notification name for a request.
  public func name(of request: Request) -> Notification.Name {
    Notification.Name("\(bundleIdentifier).\(request.rawValue)")
  }

  /// Another running copy of the app, not counting the services the copies run.
  public func otherInstance() -> pid_t? {
    let me = ProcessInfo.processInfo.processIdentifier
    return NSRunningApplication.runningApplications(withBundleIdentifier: bundleIdentifier).first {
      $0.processIdentifier != me && !$0.isTerminated && $0.executableURL?.lastPathComponent == executableName
    }?.processIdentifier
  }

  /// Start answering other copies.
  public func startListening() {
    guard observers.isEmpty else {
      return
    }
    let me = String(ProcessInfo.processInfo.processIdentifier)
    for request in [Request.quit, .show] {
      observers.append(center.addObserver(forName: name(of: request), object: me, queue: .main) { [weak self] note in
        let sender = (note.userInfo?[Self.senderKey] as? String).flatMap { pid_t($0) } ?? 0
        let window = (note.userInfo?[Self.windowKey] as? String).flatMap(WindowOpener.WindowKind.init) ?? .main
        MainActor.assumeIsolated {
          switch request {
          case .quit: self?.onQuitRequest?(sender)
          case .show: self?.onShowRequest?(window)
          }
        }
      })
    }
  }

  /// Ask another copy to do something.
  public func send(_ request: Request, to pid: pid_t, window: WindowOpener.WindowKind = .main) {
    center.postNotificationName(
      name(of: request), object: String(pid),
      userInfo: [Self.senderKey: String(ProcessInfo.processInfo.processIdentifier), Self.windowKey: window.rawValue],
      deliverImmediately: true)
  }

  /// Wait for a process to end.
  /// - Returns: Whether it ended in time.
  public func waitForExit(of pid: pid_t, timeout: Duration) async -> Bool {
    let deadline = ContinuousClock.now + timeout
    while ContinuousClock.now < deadline {
      if kill(pid, 0) != 0, errno == ESRCH {
        return true
      }
      try? await Task.sleep(for: .milliseconds(100))
    }
    return kill(pid, 0) != 0 && errno == ESRCH
  }

  /// Ask launchd to start the login agent.
  /// - Returns: Whether launchd took the request; it may still fail to start the app.
  public func kickstartLoginAgent() -> Bool {
    let process = Process()
    process.executableURL = URL(fileURLWithPath: "/bin/launchctl")
    process.arguments = ["kickstart", "gui/\(getuid())/\(bundleIdentifier)"]
    do {
      try process.run()
      process.waitUntilExit()
      return process.terminationStatus == 0
    } catch {
      return false
    }
  }

  /// Start a copy that carries on after launchd stops this one, the login agent.
  public func launchReplacement(bundleURL: URL) {
    let configuration = NSWorkspace.OpenConfiguration()
    configuration.createsNewApplicationInstance = true
    configuration.activates = false
    configuration.arguments = [LaunchRole.replacementArgument]
    NSWorkspace.shared.openApplication(at: bundleURL, configuration: configuration) { _, _ in }
  }
}
