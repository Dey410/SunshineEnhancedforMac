import Foundation

/// How this copy of the app was started.
public enum LaunchRole: Equatable, Sendable {
  /// By launchd, as the Open at Login agent, which launchd restarts if it crashes.
  case loginAgent
  /// By the login agent, to carry on after Open at Login was turned off and launchd stops the agent.
  case replacement
  /// By the user, from Finder, the Dock or Launchpad.
  case normal

  /// The argument a replacement is started with.
  public static let replacementArgument = "--replace-login-agent"

  /// Read the role from the environment and arguments.
  /// - Parameters:
  ///   - environment: The process environment; launchd names the job it started in XPC_SERVICE_NAME.
  ///   - arguments: The command line.
  ///   - agentLabel: The login agent's label, which is the bundle identifier.
  public static func detect(environment: [String: String], arguments: [String], agentLabel: String) -> LaunchRole {
    if environment["XPC_SERVICE_NAME"] == agentLabel {
      return .loginAgent
    }
    if arguments.contains(replacementArgument) {
      return .replacement
    }
    return .normal
  }
}

/// What a starting copy of the app does about other copies. Only one copy runs the service.
public enum StartupDecision: Equatable, Sendable {
  /// Nothing else runs: carry on.
  case run
  /// Another copy runs: show its window and quit.
  case showOtherAndQuit(pid_t)
  /// Ask the other copy to quit, wait for it, then carry on: the login agent takes over from
  /// the copy that turned Open at Login on, and a replacement from the agent being stopped.
  case takeOver(pid_t)
  /// Open at Login is on, so leave running to launchd's copy, which launchd restarts after a crash.
  case deferToLoginAgent

  /// - Parameters:
  ///   - role: How this copy was started.
  ///   - otherInstance: Another running copy of the app, if any.
  ///   - opensAtLogin: Whether the login agent is registered.
  public static func decide(role: LaunchRole, otherInstance: pid_t?, opensAtLogin: Bool) -> StartupDecision {
    switch (role, otherInstance) {
    case (.loginAgent, .some(let other)), (.replacement, .some(let other)):
      return .takeOver(other)
    case (.normal, .some(let other)):
      return .showOtherAndQuit(other)
    case (.normal, nil) where opensAtLogin:
      return .deferToLoginAgent
    default:
      return .run
    }
  }
}

/// The environment the service runs with: this app's, minus what would make it act as the
/// login agent itself. The app handles taking over from other copies.
public func serviceEnvironment(from environment: [String: String]) -> [String: String] {
  var environment = environment
  environment.removeValue(forKey: "XPC_SERVICE_NAME")
  return environment
}
