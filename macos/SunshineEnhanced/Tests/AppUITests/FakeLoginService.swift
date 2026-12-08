import ServiceManagement

@testable import AppUI

/// Stands in for launchd's agent registration.
@MainActor
final class FakeLoginService: LoginService {
  var status: SMAppService.Status
  var calls: [String] = []
  /// Thrown by register, when set.
  var registerError: (any Error)?

  init(status: SMAppService.Status) {
    self.status = status
  }

  func register() throws {
    calls.append("register")
    if let registerError {
      throw registerError
    }
    status = .enabled
  }

  func unregister() throws {
    calls.append("unregister")
    status = .notRegistered
  }
}
