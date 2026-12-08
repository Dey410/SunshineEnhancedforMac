import Foundation
import Testing

@testable import HostKit

private let fingerprint = "a0c40da354d5d02981377eaf1a4e6aadc531b088abfcde25a1a0b6620c6ddfef"

@Suite struct ServiceMessageTests {
  @Test func readyLineGivesPortAndFingerprint() {
    let line = #"{"type":"ready","https_port":47990,"cert_sha256":"\#(fingerprint.uppercased())"}"#
    #expect(ServiceMessage.decode(line: line) == .ready(httpsPort: 47990, certSHA256: fingerprint))
  }

  @Test(arguments: [
    #"{"type":"ready","https_port":0,"cert_sha256":"\#(fingerprint)"}"#,
    #"{"type":"ready","https_port":70000,"cert_sha256":"\#(fingerprint)"}"#,
    #"{"type":"ready","https_port":"47990","cert_sha256":"\#(fingerprint)"}"#,
    #"{"type":"ready","https_port":47990,"cert_sha256":"abc"}"#,
    #"{"type":"ready","https_port":47990,"cert_sha256":"\#(String(repeating: "g", count: 64))"}"#,
    #"{"type":"ready","https_port":47990}"#,
  ])
  func malformedReadyLinesAreIgnored(line: String) {
    #expect(ServiceMessage.decode(line: line) == nil)
  }

  @Test func everyEventTheServiceSendsIsKnown() {
    for kind in ServiceEvent.Kind.allCases {
      let line = #"{"type":"\#(kind.rawValue)","name":"桌面"}"#
      #expect(ServiceMessage.decode(line: line) == .event(ServiceEvent(kind: kind, name: "桌面")))
    }
    #expect(ServiceEvent.Kind.allCases.map(\.rawValue).sorted() ==
      ["client_connected", "launch_error", "paired", "pin_required", "stream_paused", "stream_started", "stream_stopped"])
  }

  @Test func eventWithoutNameHasAnEmptyName() {
    #expect(ServiceMessage.decode(line: #"{"type":"pin_required"}"#) == .event(ServiceEvent(kind: .pinRequired, name: "")))
  }

  @Test(arguments: ["", "not json", "[1,2]", #"{"name":"x"}"#, #"{"type":"something_new"}"#, #"{"type":5}"#])
  func unknownOrMalformedLinesAreIgnored(line: String) {
    #expect(ServiceMessage.decode(line: line) == nil)
  }

  @Test func routesRequestGivesItsNumber() {
    #expect(routesRequestID(line: #"{"type":"routes_request","id":7}"#) == 7)
    #expect(routesRequestID(line: #"{"type":"routes_request","id":0}"#) == 0)
    #expect(ServiceMessage.decode(line: #"{"type":"routes_request","id":7}"#) == nil,
            "the app answers it itself; it is no message for the rest of the app")
  }

  @Test(arguments: [
    "", "not json", "[7]", #"{"id":7}"#, #"{"type":"routes","id":7}"#, #"{"type":"routes_request"}"#,
    #"{"type":"routes_request","id":-1}"#, #"{"type":"routes_request","id":1.5}"#,
    #"{"type":"routes_request","id":"7"}"#, #"{"type":"routes_request","id":true}"#,
  ])
  func malformedRoutesRequestsAreIgnored(line: String) {
    #expect(routesRequestID(line: line) == nil)
  }

  @Test func routesLineCarriesTheDumpInBase64() throws {
    let line = routesLine(id: 3, dump: Data([0x00, 0x01, 0x02, 0xff]))
    #expect(line.hasSuffix("\n") && line.filter { $0 == "\n" }.count == 1)
    let object = try #require(try JSONSerialization.jsonObject(with: Data(line.utf8)) as? [String: Any])
    #expect(object["type"] as? String == "routes")
    #expect(object["id"] as? Int == 3)
    #expect(object["dump"] as? String == "AAEC/w==")
    #expect(routesLine(id: 4, dump: Data()) == "{\"type\":\"routes\",\"id\":4,\"dump\":\"\"}\n")
  }

  @Test func tokenLineIsWhatTheServiceParses() {
    #expect(tokenLine("00ff") == "{\"token\":\"00ff\"}\n")
  }

  @Test func tokensAreLongRandomHex() {
    let first = makeToken()
    let second = makeToken()
    #expect(first.count == 64)
    #expect(first.allSatisfy { $0.isHexDigit && !$0.isUppercase })
    #expect(first != second)
  }
}

@Suite struct LineSplitterTests {
  @Test func linesSplitAcrossChunksAreJoined() {
    var splitter = LineSplitter()
    #expect(splitter.append(Data("{\"type\":".utf8)).isEmpty)
    #expect(splitter.append(Data("\"paired\"}\nsecond\nthi".utf8)) == ["{\"type\":\"paired\"}", "second"])
    #expect(splitter.append(Data("rd\n".utf8)) == ["third"])
  }

  @Test func emptyLinesAreKept() {
    var splitter = LineSplitter()
    #expect(splitter.append(Data("\n\n".utf8)) == ["", ""])
  }

  @Test func overlongLineIsDroppedAndTheNextOneKept() {
    var splitter = LineSplitter()
    #expect(splitter.append(Data(repeating: UInt8(ascii: "a"), count: LineSplitter.maxLineLength + 10)).isEmpty)
    #expect(splitter.append(Data("still the long one\nnext\n".utf8)) == ["next"])
  }

  @Test func invalidUTF8IsReplaced() {
    var splitter = LineSplitter()
    let lines = splitter.append(Data([0x69, 0xff, 0x0a]))
    #expect(lines.count == 1)
    #expect(lines[0].hasPrefix("i"))
  }
}

@Suite struct ServiceExitTests {
  @Test func exitStatusesAreRead() {
    #expect(ServiceExit(waitStatus: 0) == .exited(code: 0))
    #expect(ServiceExit(waitStatus: 1 << 8) == .exited(code: 1))
    #expect(ServiceExit(waitStatus: 75 << 8) == .restartRequested)
  }

  @Test func signalsAreRead() {
    #expect(ServiceExit(waitStatus: SIGKILL) == .signaled(SIGKILL))
    #expect(ServiceExit(waitStatus: SIGSEGV | 0x80) == .signaled(SIGSEGV))  // with a core dump
  }
}

@Suite struct SupervisorPolicyTests {
  private let now = Date(timeIntervalSince1970: 1_000_000)

  @Test func stopTheUserAskedForStaysStopped() {
    var policy = SupervisorPolicy()
    #expect(policy.decide(exit: .signaled(SIGTERM), stopRequested: true, now: now) == .stayStopped)
    #expect(policy.decide(exit: .exited(code: 1), stopRequested: true, now: now) == .stayStopped)
  }

  @Test func restartRequestRestartsWithoutSpendingTheBudget() {
    var policy = SupervisorPolicy(budget: RestartBudget(window: 60, limit: 1))
    for _ in 0..<5 {
      #expect(policy.decide(exit: .restartRequested, stopRequested: false, now: now) == .restart)
    }
    #expect(policy.decide(exit: .exited(code: 1), stopRequested: false, now: now) == .restart)
  }

  @Test func quittingOnPurposeStaysStopped() {
    var policy = SupervisorPolicy()
    #expect(policy.decide(exit: .exited(code: 0), stopRequested: false, now: now) == .stayStopped)
  }

  @Test func crashesRestartUntilTheBudgetRunsOut() {
    var policy = SupervisorPolicy(budget: RestartBudget(window: 60, limit: 3))
    #expect(policy.decide(exit: .signaled(SIGSEGV), stopRequested: false, now: now) == .restart)
    #expect(policy.decide(exit: .exited(code: 1), stopRequested: false, now: now.addingTimeInterval(1)) == .restart)
    #expect(policy.decide(exit: .exited(code: 1), stopRequested: false, now: now.addingTimeInterval(2)) == .restart)
    #expect(policy.decide(exit: .exited(code: 1), stopRequested: false, now: now.addingTimeInterval(3)) ==
      .giveUp(.exited(code: 1)))
  }

  @Test func oldCrashesStopCounting() {
    var policy = SupervisorPolicy(budget: RestartBudget(window: 60, limit: 1))
    #expect(policy.decide(exit: .exited(code: 1), stopRequested: false, now: now) == .restart)
    #expect(policy.decide(exit: .exited(code: 1), stopRequested: false, now: now.addingTimeInterval(30)) ==
      .giveUp(.exited(code: 1)))
    #expect(policy.decide(exit: .exited(code: 1), stopRequested: false, now: now.addingTimeInterval(61)) == .restart)
  }

  @Test func resetForgetsCrashes() {
    var policy = SupervisorPolicy(budget: RestartBudget(window: 60, limit: 1))
    #expect(policy.decide(exit: .exited(code: 1), stopRequested: false, now: now) == .restart)
    policy.reset()
    #expect(policy.decide(exit: .exited(code: 1), stopRequested: false, now: now) == .restart)
  }
}
