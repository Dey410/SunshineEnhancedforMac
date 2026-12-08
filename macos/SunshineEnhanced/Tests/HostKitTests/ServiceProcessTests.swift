import Foundation
import Testing

@testable import HostKit

/// Collects what a ServiceProcess reports from its threads.
private final class Recorder: @unchecked Sendable {
  private let lock = NSLock()
  private var received: [ServiceMessage] = []
  private var ending: ServiceExit?
  private let ended = DispatchSemaphore(value: 0)

  var messages: [ServiceMessage] { lock.withLock { received } }

  func message(_ message: ServiceMessage) {
    lock.withLock { received.append(message) }
  }

  func exit(_ exit: ServiceExit) {
    lock.withLock { ending = exit }
    ended.signal()
  }

  func waitForExit(seconds: Double = 10) -> ServiceExit? {
    guard ended.wait(timeout: .now() + seconds) == .success else {
      return nil
    }
    return lock.withLock { ending }
  }

  func waitForMessages(_ count: Int, seconds: Double = 10) -> Bool {
    let deadline = Date().addingTimeInterval(seconds)
    while Date() < deadline {
      if messages.count >= count {
        return true
      }
      usleep(10_000)
    }
    return false
  }
}

private let fingerprint = "a0c40da354d5d02981377eaf1a4e6aadc531b088abfcde25a1a0b6620c6ddfef"
private let readyLine = #"{"type":"ready","https_port":47990,"cert_sha256":"\#(fingerprint)"}"#

/// A fake service: /bin/sh running a script, which gets `--native-host-fd=3` as $1.
private func fakeService(_ script: String, environment: [String: String] = [:], recorder: Recorder) -> ServiceProcess {
  ServiceProcess(
    launch: .init(executable: URL(fileURLWithPath: "/bin/sh"), arguments: ["-c", script, "fake-service"],
                  environment: environment),
    onMessage: { recorder.message($0) },
    onExit: { recorder.exit($0) })
}

@Suite struct ServiceProcessTests {
  @Test func appAnswersTheServicesRoutingTableRequests() throws {
    let recorder = Recorder()
    let replies = FileManager.default.temporaryDirectory.appending(path: "routes-\(UUID().uuidString)")
    defer { try? FileManager.default.removeItem(at: replies) }
    let process = fakeService(
      """
      IFS= read -r line <&3 || exit 6
      printf '%s\\n' '{"type":"routes_request","id":7}' >&3
      IFS= read -r reply <&3 || exit 7
      printf '%s\\n' "$reply" > "$REPLIES"
      printf '%s\\n' '{"type":"routes_request","id":8}' >&3
      IFS= read -r reply <&3 || exit 8
      printf '%s\\n' "$reply" >> "$REPLIES"
      exit 0
      """,
      environment: ["REPLIES": replies.path],
      recorder: recorder)
    try process.start(token: makeToken())

    #expect(recorder.waitForExit() == .exited(code: 0))
    #expect(recorder.messages.isEmpty, "requests are answered, not passed on")
    let lines = try String(contentsOf: replies, encoding: .utf8).split(separator: "\n")
    #expect(lines.count == 2)
    for (line, id) in zip(lines, [7, 8]) {
      let object = try #require(try JSONSerialization.jsonObject(with: Data(line.utf8)) as? [String: Any])
      #expect(object["type"] as? String == "routes")
      #expect(object["id"] as? Int == id)
      let dump = try #require(Data(base64Encoded: object["dump"] as? String ?? ""))
      #expect((routingMessageCount(dump) ?? 0) > 0, "the answer is this Mac's routing table")
    }
  }

  @Test func serviceGetsTheTokenAndItsMessagesArrive() throws {
    let recorder = Recorder()
    let token = makeToken()
    let process = fakeService(
      """
      [ "$1" = "--native-host-fd=3" ] || exit 5
      IFS= read -r line <&3 || exit 6
      [ "$line" = "$EXPECTED" ] || exit 7
      printf '%s\\n' '\(readyLine)' >&3
      printf '%s\\n' 'not a message' >&3
      printf '%s\\n' '{"type":"stream_started","name":"Desktop"}' >&3
      exit 0
      """,
      environment: ["EXPECTED": String(tokenLine(token).dropLast())],
      recorder: recorder)
    try process.start(token: token)

    #expect(recorder.waitForExit() == .exited(code: 0))
    #expect(recorder.messages == [
      .ready(httpsPort: 47990, certSHA256: fingerprint),
      .event(ServiceEvent(kind: .streamStarted, name: "Desktop")),
    ])
    #expect(process.processID == nil)
  }

  @Test func onlyTheStandardStreamsAndTheSocketReachTheService() throws {
    // The test runner has plenty of other descriptors open; none may leak into the service.
    let recorder = Recorder()
    let process = fakeService(
      """
      [ -S /dev/fd/3 ] || exit 8
      fd=4
      while [ $fd -lt 64 ]; do
        [ -e /dev/fd/$fd ] && exit 9
        fd=$((fd + 1))
      done
      exit 0
      """,
      recorder: recorder)
    try process.start(token: makeToken())
    #expect(recorder.waitForExit() == .exited(code: 0))
  }

  @Test func restartExitCodeAsksForARestart() throws {
    let recorder = Recorder()
    let process = fakeService("IFS= read -r line <&3; exit 75", recorder: recorder)
    try process.start(token: makeToken())
    #expect(recorder.waitForExit() == .restartRequested)
  }

  @Test func terminateEndsTheService() throws {
    let recorder = Recorder()
    let process = fakeService("IFS= read -r line <&3; printf '%s\\n' '\(readyLine)' >&3; exec /bin/sleep 30",
                              recorder: recorder)
    try process.start(token: makeToken())
    #expect(recorder.waitForMessages(1))
    #expect(process.processID != nil)
    process.terminate()
    #expect(recorder.waitForExit() == .signaled(SIGTERM))
  }

  @Test func forceKillEndsAServiceThatIgnoresTerminate() throws {
    let recorder = Recorder()
    let process = fakeService(
      "trap '' TERM; IFS= read -r line <&3; printf '%s\\n' '\(readyLine)' >&3; while :; do /bin/sleep 1; done",
      recorder: recorder)
    try process.start(token: makeToken())
    #expect(recorder.waitForMessages(1))
    process.terminate()
    #expect(recorder.waitForExit(seconds: 0.5) == nil)
    process.forceKill()
    #expect(recorder.waitForExit() == .signaled(SIGKILL))
  }

  @Test func aRunningServiceCantStartTwice() throws {
    let recorder = Recorder()
    let process = fakeService("exec /bin/sleep 30", recorder: recorder)
    try process.start(token: makeToken())
    #expect(throws: ServiceProcessError.alreadyRunning) {
      try process.start(token: makeToken())
    }
    process.forceKill()
    #expect(recorder.waitForExit() == .signaled(SIGKILL))
  }

  @Test func aServiceThatEndedCanStartAgain() throws {
    let first = Recorder()
    let second = Recorder()
    let recorders = [first, second]
    let started = NSLock()
    nonisolated(unsafe) var runs = 0
    let process = ServiceProcess(
      launch: .init(executable: URL(fileURLWithPath: "/bin/sh"), arguments: ["-c", "exit 75"], environment: [:]),
      onMessage: { _ in },
      onExit: { exit in
        let run = started.withLock {
          runs += 1
          return runs - 1
        }
        recorders[min(run, 1)].exit(exit)
      })
    try process.start(token: makeToken())
    #expect(first.waitForExit() == .restartRequested)
    try process.start(token: makeToken())
    #expect(second.waitForExit() == .restartRequested)
  }

  @Test func missingExecutableFailsToStart() {
    let process = ServiceProcess(launch: .init(executable: URL(fileURLWithPath: "/nonexistent/service")),
                                 onMessage: { _ in }, onExit: { _ in })
    #expect(throws: ServiceProcessError.spawn(errno: ENOENT)) {
      try process.start(token: makeToken())
    }
    #expect(process.processID == nil)
  }

  @Test func signalsToAStoppedServiceDoNothing() {
    let process = ServiceProcess(launch: .init(executable: URL(fileURLWithPath: "/bin/sh")),
                                 onMessage: { _ in }, onExit: { _ in })
    process.terminate()
    process.forceKill()
    #expect(process.processID == nil)
  }
}
