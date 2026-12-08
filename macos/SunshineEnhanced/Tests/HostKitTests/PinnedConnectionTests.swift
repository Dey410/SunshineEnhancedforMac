import Foundation
import Testing

@testable import HostKit

/// Runs Tests/Fixtures/fake_service.py, which speaks the service's protocol over a real socket and
/// serves HTTPS with a certificate of its own, to check the whole path: the token goes out, the
/// ready line comes back, and the client trusts that certificate and no other.
@Suite(.enabled(if: FileManager.default.isExecutableFile(atPath: "/usr/bin/python3")
  && FileManager.default.isExecutableFile(atPath: "/usr/bin/openssl")))
struct PinnedConnectionTests {
  private static let script = URL(fileURLWithPath: #filePath)
    .deletingLastPathComponent().deletingLastPathComponent().appending(path: "Fixtures/fake_service.py")

  private final class Ready: @unchecked Sendable {
    private let lock = NSLock()
    private var value: (port: UInt16, fingerprint: String)?
    private let arrived = DispatchSemaphore(value: 0)
    private let ended = DispatchSemaphore(value: 0)

    func message(_ message: ServiceMessage) {
      if case .ready(let port, let fingerprint) = message {
        lock.withLock { value = (port, fingerprint) }
        arrived.signal()
      }
    }

    func exited() { ended.signal() }

    func wait() -> (port: UInt16, fingerprint: String)? {
      guard arrived.wait(timeout: .now() + 20) == .success else {
        return nil
      }
      return lock.withLock { value }
    }

    func waitForExit() -> Bool { ended.wait(timeout: .now() + 10) == .success }
  }

  @Test func clientTrustsOnlyTheCertificateTheServiceAnnounced() async throws {
    let ready = Ready()
    let process = ServiceProcess(launch: .init(executable: Self.script), onMessage: ready.message) { _ in
      ready.exited()
    }
    let token = String(repeating: "ab", count: 16)
    try process.start(token: token)
    defer {
      process.terminate()
      _ = ready.waitForExit()
    }
    let announced = try #require(ready.wait(), "the fake service didn't send its ready line")

    let pinned = APIClient(endpoint: .loopback(port: announced.port, token: token, certSHA256: announced.fingerprint))
    #expect(try await pinned.config().hostName == "Fake Service")
    #expect(try await pinned.hostInfo().netLinkSpeedMbps == 1000)
    #expect(try await pinned.updateStatus().currentVersion == "0.0.0-fake")
    #expect(try await pinned.setLiveBitrate(kbps: 55_000, clientUUID: "c1").sessionsUpdated == 1)
    try await pinned.requestKeyframe()
    let customApp = AppEntry(name: "Notes", detached: [#"open -a "/System/Applications/Notes.app""#])
    #expect(try await pinned.saveApp(customApp, index: nil))
    let listed = try await pinned.apps()
    let created = try #require(listed.first { $0.name == "Notes" })
    #expect(try await pinned.reorderApps(uuids: [created.uuid]))
    #expect(try await pinned.deleteApp(uuid: created.uuid, index: nil))

    let otherCertificate = String(repeating: "0", count: 64)
    let impostor = APIClient(endpoint: .loopback(port: announced.port, token: token, certSHA256: otherCertificate))
    await #expect(throws: (any Error).self) { try await impostor.config() }

    let wrongToken = APIClient(endpoint: .loopback(port: announced.port, token: "cd", certSHA256: announced.fingerprint))
    await #expect(throws: APIError.http(status: 401)) { try await wrongToken.config() }
  }

  @Test func serviceEndsWhenTheAppGoesAway() throws {
    let ready = Ready()
    let process = ServiceProcess(launch: .init(executable: Self.script), onMessage: ready.message) { _ in
      ready.exited()
    }
    try process.start(token: String(repeating: "cd", count: 16))
    #expect(ready.wait() != nil)
    process.terminate()
    #expect(ready.waitForExit())
  }
}
