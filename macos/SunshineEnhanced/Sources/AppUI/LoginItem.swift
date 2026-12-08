import AppKit
import HostKit
import Observation
import ServiceManagement

/// What LoginItem needs from SMAppService, so tests can stand in for launchd.
@MainActor
public protocol LoginService: AnyObject {
  /// The agent's state, as System Settings knows it.
  var status: SMAppService.Status { get }
  /// Register the agent; launchd loads it and, since it runs at load, starts it.
  func register() throws
  /// Unregister the agent; launchd stops it.
  func unregister() throws
}

extension SMAppService: LoginService {}

/// Open at Login: the launchd agent in Contents/Library/LaunchAgents, whose label is the bundle
/// identifier. launchd starts the app at login and starts it again if it crashes.
@MainActor
@Observable
public final class LoginItem {
  /// The agent's state, as System Settings knows it.
  public private(set) var status: SMAppService.Status
  /// Why the last change failed, until the next one.
  public private(set) var error: String?
  /// Whether launchd didn't start the agent although it is on, even after registering it again.
  ///
  /// When the app isn't signed by a developer team, launchd runs the agent only as the exact build
  /// that registered it, and refuses a reinstalled one ("Launch Constraint Violation").
  public private(set) var refusedByLaunchd = false

  @ObservationIgnored private let service: any LoginService
  @ObservationIgnored private let role: LaunchRole
  @ObservationIgnored private let launchReplacement: @MainActor () -> Void

  /// - Parameters:
  ///   - plistName: The agent's plist in Contents/Library/LaunchAgents.
  ///   - role: How this copy started; the agent itself needs a replacement when turned off.
  ///   - launchReplacement: Starts a copy that carries on once launchd stops this one.
  public convenience init(plistName: String, role: LaunchRole,
                          launchReplacement: @escaping @MainActor () -> Void) {
    self.init(service: SMAppService.agent(plistName: plistName), role: role, launchReplacement: launchReplacement)
  }

  /// - Parameters:
  ///   - service: The agent.
  ///   - role: How this copy started; the agent itself needs a replacement when turned off.
  ///   - launchReplacement: Starts a copy that carries on once launchd stops this one.
  init(service: any LoginService, role: LaunchRole, launchReplacement: @escaping @MainActor () -> Void) {
    self.service = service
    status = service.status
    self.role = role
    self.launchReplacement = launchReplacement
  }

  /// Whether the app opens at login.
  public var isEnabled: Bool {
    status == .enabled
  }

  /// Whether the user has to allow it in System Settings first.
  public var needsApproval: Bool {
    status == .requiresApproval
  }

  /// Read the state again, as after the user changed it in System Settings.
  public func refresh() {
    status = service.status
    if status != .enabled {
      refusedByLaunchd = false
    }
  }

  /// Note that launchd was asked to start the agent and didn't, so the user can be told how to fix it.
  public func launchdDidntStartAgent() {
    refresh()
    refusedByLaunchd = status == .enabled
  }

  /// Register the agent again, so launchd runs this build of the app.
  ///
  /// Only for a copy launchd didn't start: unregistering stops launchd's copy.
  ///
  /// - Returns: Whether the agent is on afterwards.
  @discardableResult
  public func registerAgain() -> Bool {
    error = nil
    do {
      try service.unregister()
      try service.register()
    } catch {
      self.error = error.localizedDescription
    }
    refresh()
    return isEnabled
  }

  /// Register the agent again until launchd starts it, as launchd refuses a reinstalled build at
  /// first; then note whether it still refuses.
  ///
  /// Registering again only helps once Background Task Management has replaced its record of the
  /// old build, which it does on its own within seconds of launchd refusing the new one. Until
  /// then, launchd takes the new registration with the old record and goes on refusing.
  ///
  /// - Parameters:
  ///   - attempts: How many times to register it.
  ///   - interval: How long launchd gets to start it after each time.
  ///   - agentRuns: Whether launchd's copy of the app runs.
  /// - Returns: Whether launchd's copy runs.
  public func registerUntilLaunchdStartsAgent(attempts: Int, interval: Duration,
                                              agentRuns: () -> Bool) async -> Bool {
    for _ in 0..<attempts {
      if agentRuns() {
        return true
      }
      guard registerAgain() else {
        break
      }
      try? await Task.sleep(for: interval)
    }
    if agentRuns() {
      return true
    }
    launchdDidntStartAgent()
    return false
  }

  /// Turn Open at Login on or off.
  ///
  /// Turning it on makes launchd start its own copy right away, which takes over from this one.
  /// Turning it off stops launchd's copy, so when this is that copy, a replacement starts first.
  public func setEnabled(_ enabled: Bool) {
    error = nil
    do {
      if enabled {
        try service.register()
        if service.status == .requiresApproval {
          SMAppService.openSystemSettingsLoginItems()
        }
      } else {
        if role == .loginAgent {
          launchReplacement()
        }
        try service.unregister()
      }
    } catch {
      self.error = error.localizedDescription
    }
    refresh()
  }

  /// Open System Settings › General › Login Items.
  public func openSystemSettings() {
    SMAppService.openSystemSettingsLoginItems()
  }
}
