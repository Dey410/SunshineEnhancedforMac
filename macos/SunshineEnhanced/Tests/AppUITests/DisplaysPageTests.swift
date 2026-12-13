import HostKit
import Testing

@testable import AppUI

@MainActor
@Suite struct DisplaysPageTests {
  @Test func layoutFollowsTheConnectionUnlessLocked() {
    func plan(lock: String = "", denied: Bool = false) -> [String] {
      LayoutPlan.paths.map { LayoutPlan.layout(over: $0, lockedTo: lock, localNetworkDenied: denied) }
    }
    #expect(plan() == ["extended", "extended", "exclusive"])
    // Without Local Network access home Wi-Fi can't be told from a remote connection.
    #expect(plan(denied: true) == ["extended", "exclusive", "exclusive"])
    #expect(plan(lock: "extended", denied: true) == ["extended", "extended", "extended"])
    #expect(plan(lock: "exclusive") == ["exclusive", "exclusive", "exclusive"])
    // Only these two are locks.
    #expect(plan(lock: "automatic") == plan())
  }

  @Test func modesReadTheSameEverywhere() {
    #expect(Formatting.mode(width: 2560, height: 1440, refresh: 60) == "2560 × 1440 · 60 Hz")
    #expect(Formatting.mode(width: 1920, height: 1080, refresh: 59.94) == "1920 × 1080 · 59.94 Hz")
    #expect(Formatting.scale(0) == "100%")
    #expect(Formatting.scale(150) == "150%")
  }

  @Test func physicalDisplaysComeWithTheirModeMainFirst() async throws {
    let stub = ServiceStub.typical()
    stub.set("/api/clients/display-layout", """
      {"status":true,"nodes":[
        {"id":"2","label":"Side","kind":"physical","primary":false,"mode":{"width":1920,"height":1080,"refresh_hz":60,"hdr":false}},
        {"id":"u1","label":"iPad","kind":"client","mode":{"width":2752,"height":2064,"refresh_hz":120,"hdr":false}},
        {"id":"1","label":"Studio Display","kind":"physical","primary":true,"mode":{"width":5120,"height":2880,"refresh_hz":60,"hdr":false}},
        {"id":"3","label":"Old service","kind":"physical"}
      ],"layout":{"version":1,"placements":{}}}
      """)
    let displays = try await stub.client.clientDisplayLayout().physicalNodes
    #expect(displays.map(\.id) == ["1", "2", "3"])
    #expect(displays[0].mode == .init(width: 5120, height: 2880, refreshHz: 60))
    #expect(displays[2].mode == nil)
  }
}
