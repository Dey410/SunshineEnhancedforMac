import Foundation
import Testing

@testable import HostKit

/// Collects a supervisor's states and events from its queue.
private final class SupervisorLog: @unchecked Sendable {
  private let lock = NSLock()
  private var recordedStates: [ServiceSupervisor.State] = []
  private var recordedEvents: [ServiceEvent] = []

  var states: [ServiceSupervisor.State] { lock.withLock { recordedStates } }
  var events: [ServiceEvent] { lock.withLock { recordedEvents } }

  func record(_ state: ServiceSupervisor.State) {
    lock.withLock { recordedStates.append(state) }
  }

  func record(_ event: ServiceEvent) {
    lock.withLock { recordedEvents.append(event) }
  }

  /// Waits until the states satisfy a condition.
  func wait(seconds: Double = 10, until condition: ([ServiceSupervisor.State]) -> Bool) -> Bool {
    let deadline = Date().addingTimeInterval(seconds)
    while Date() < deadline {
      if condition(states) {
        return true
      }
      usleep(10_000)
    }
    return condition(states)
  }

  /// The endpoints of every time it became ready.
  var endpoints: [APIEndpoint] {
    states.compactMap {
      if case .running(let endpoint) = $0 {
        return endpoint
      }
      return nil
    }
  }
}

/// A completion that can be waited for.
private final class Completion: @unchecked Sendable {
  private let done = DispatchSemaphore(value: 0)

  func callAsFunction() {
    done.signal()
  }

  func wait(seconds: Double = 10) -> Bool {
    done.wait(timeout: .now() + seconds) == .success
  }
}

private let fingerprint = "a0c40da354d5d02981377eaf1a4e6aadc531b088abfcde25a1a0b6620c6ddfef"
private let readyLine = #"{"type":"ready","https_port":47990,"cert_sha256":"\#(fingerprint)"}"#

/// A scratch folder for one test's files.
private func scratch() throws -> URL {
  let url = FileManager.default.temporaryDirectory.appending(path: "supervisor-\(UUID().uuidString)")
  try FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
  return url
}

/// Counts runs of a fake service in a file, so a test can see how often it was started.
private let countRun = #"n=$(cat "$COUNT" 2>/dev/null || echo 0); n=$((n + 1)); echo $n > "$COUNT""#

private func runs(_ folder: URL) -> Int {
  (try? String(contentsOf: folder.appending(path: "count"), encoding: .utf8))
    .flatMap { Int($0.trimmingCharacters(in: .whitespacesAndNewlines)) } ?? 0
}

private func supervisor(_ script: String, folder: URL, log: SupervisorLog, executable: String = "/bin/sh",
                        budget: RestartBudget = RestartBudget(),
                        timing: ServiceSupervisor.Timing = .init(crashRestartDelay: 0.01, stopTimeout: 5))
  -> ServiceSupervisor
{
  ServiceSupervisor(
    launch: .init(executable: URL(fileURLWithPath: executable), arguments: ["-c", script, "fake-service"],
                  environment: ["COUNT": folder.appending(path: "count").path,
                                "TOKEN_FILE": folder.appending(path: "token").path]),
    budget: budget, timing: timing,
    onState: { log.record($0) },
    onEvent: { log.record($0) })
}

private let readyAndWait = """
  \(countRun)
  IFS= read -r line <&3
  printf '%s' "$line" > "$TOKEN_FILE"
  printf '%s\\n' '\(readyLine)' >&3
  printf '%s\\n' '{"type":"stream_started","name":"Desktop"}' >&3
  exec /bin/sleep 30
  """

@Suite struct ServiceSupervisorTests {
  @Test func startedServiceBecomesReadyAndStops() throws {
    let folder = try scratch()
    let log = SupervisorLog()
    let service = supervisor(readyAndWait, folder: folder, log: log)
    service.start()

    #expect(log.wait { $0.count == 2 })
    let endpoint = try #require(log.endpoints.first)
    #expect(log.states == [.starting, .running(endpoint)])
    #expect(endpoint.baseURL.absoluteString == "https://127.0.0.1:47990")
    #expect(endpoint.certSHA256 == fingerprint)
    let sent = try String(contentsOf: folder.appending(path: "token"), encoding: .utf8)
    #expect(sent + "\n" == tokenLine(endpoint.token))
    #expect(log.wait { _ in log.events == [ServiceEvent(kind: .streamStarted, name: "Desktop")] })
    #expect(service.currentState == .running(endpoint))

    let stopped = Completion()
    service.stop { stopped() }
    #expect(stopped.wait())
    #expect(log.states.suffix(2) == [.stopping, .stopped])
    #expect(service.currentState == .stopped)
  }

  @Test func restartRequestStartsItAgainAtOnce() throws {
    let folder = try scratch()
    let log = SupervisorLog()
    let service = supervisor(
      """
      \(countRun)
      [ "$n" -eq 1 ] && exit 75
      IFS= read -r line <&3
      printf '%s\\n' '\(readyLine)' >&3
      exec /bin/sleep 30
      """,
      folder: folder, log: log, timing: .init(crashRestartDelay: 30, stopTimeout: 5))
    service.start()
    #expect(log.wait { _ in !log.endpoints.isEmpty })
    #expect(runs(folder) == 2)
    let stopped = Completion()
    service.stop { stopped() }
    #expect(stopped.wait())
  }

  @Test func crashesRestartUntilTheBudgetRunsOut() throws {
    let folder = try scratch()
    let log = SupervisorLog()
    let service = supervisor("\(countRun); exit 3", folder: folder, log: log,
                             budget: RestartBudget(window: 60, limit: 2))
    service.start()
    #expect(log.wait { $0.last == .failed(.exited(code: 3)) })
    #expect(runs(folder) == 3)

    // Starting by hand forgets the crashes.
    service.start()
    #expect(log.wait { _ in runs(folder) == 6 })
    #expect(log.wait { $0.last == .failed(.exited(code: 3)) })
  }

  @Test func restartGivesTheServiceANewToken() throws {
    let folder = try scratch()
    let log = SupervisorLog()
    let service = supervisor(readyAndWait, folder: folder, log: log)
    service.start()
    #expect(log.wait { _ in log.endpoints.count == 1 })
    service.restart()
    #expect(log.wait { _ in log.endpoints.count == 2 })
    let endpoints = log.endpoints
    #expect(endpoints[0].token != endpoints[1].token)
    #expect(log.states.contains(.stopping))
    #expect(runs(folder) == 2)
    let stopped = Completion()
    service.stop { stopped() }
    #expect(stopped.wait())
  }

  @Test func restartOfAStoppedServiceStartsIt() throws {
    let folder = try scratch()
    let log = SupervisorLog()
    let service = supervisor(readyAndWait, folder: folder, log: log)
    service.restart()
    #expect(log.wait { _ in log.endpoints.count == 1 })
    let stopped = Completion()
    service.stop { stopped() }
    #expect(stopped.wait())
  }

  @Test func startWhileStoppingStartsAgainOnceStopped() throws {
    let folder = try scratch()
    let log = SupervisorLog()
    let service = supervisor(readyAndWait, folder: folder, log: log)
    service.start()
    #expect(log.wait { _ in log.endpoints.count == 1 })
    service.stop()
    service.start()
    #expect(log.wait { _ in log.endpoints.count == 2 })
    #expect(runs(folder) == 2)
    let stopped = Completion()
    service.stop { stopped() }
    #expect(stopped.wait())
  }

  @Test func startingARunningServiceDoesNothing() throws {
    let folder = try scratch()
    let log = SupervisorLog()
    let service = supervisor(readyAndWait, folder: folder, log: log)
    service.start()
    #expect(log.wait { _ in log.endpoints.count == 1 })
    service.start()
    usleep(200_000)
    #expect(runs(folder) == 1)
    let stopped = Completion()
    service.stop { stopped() }
    #expect(stopped.wait())
  }

  @Test func stopDuringTheCrashDelayCancelsTheRestart() throws {
    let folder = try scratch()
    let log = SupervisorLog()
    let service = supervisor("\(countRun); exit 3", folder: folder, log: log,
                             timing: .init(crashRestartDelay: 1, stopTimeout: 5))
    service.start()
    #expect(log.wait { _ in runs(folder) == 1 })
    usleep(200_000)  // let the supervisor see the exit and schedule the restart
    let stopped = Completion()
    service.stop { stopped() }
    #expect(stopped.wait())
    #expect(service.currentState == .stopped)
    usleep(1_200_000)
    #expect(runs(folder) == 1)
    #expect(service.currentState == .stopped)
  }

  @Test func serviceThatIgnoresStopIsKilled() throws {
    let folder = try scratch()
    let log = SupervisorLog()
    let service = supervisor(
      "trap '' TERM; IFS= read -r line <&3; printf '%s\\n' '\(readyLine)' >&3; while :; do /bin/sleep 1; done",
      folder: folder, log: log, timing: .init(crashRestartDelay: 0.01, stopTimeout: 0.3))
    service.start()
    #expect(log.wait { _ in log.endpoints.count == 1 })
    let stopped = Completion()
    service.stop { stopped() }
    #expect(stopped.wait())
    #expect(service.currentState == .stopped)
  }

  @Test func stopWhenNothingRunsCompletesAtOnce() throws {
    let log = SupervisorLog()
    let service = supervisor("exit 0", folder: try scratch(), log: log)
    let stopped = Completion()
    service.stop { stopped() }
    #expect(stopped.wait())
    service.stop()
    #expect(log.states.isEmpty)
  }

  @Test func quittingOnPurposeLeavesItStopped() throws {
    let log = SupervisorLog()
    let service = supervisor("IFS= read -r line <&3; exit 0", folder: try scratch(), log: log)
    service.start()
    #expect(log.wait { $0 == [.starting, .stopped] })
  }

  @Test func missingServiceIsUnavailable() throws {
    let log = SupervisorLog()
    let service = supervisor("exit 0", folder: try scratch(), log: log, executable: "/nonexistent/service")
    service.start()
    #expect(log.wait { $0 == [.unavailable(.spawn(errno: ENOENT))] })
  }
}
