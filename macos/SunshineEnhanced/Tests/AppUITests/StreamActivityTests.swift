import Foundation
import HostKit
import Testing

@testable import AppUI

/// The service's events arrive more than once per stream; these follow the order it sends them in.
@Suite struct StreamActivityTests {
  private let start = Date(timeIntervalSince1970: 1_000_000)

  private func notices(_ events: [(ServiceEvent.Kind, String, TimeInterval)]) -> [StreamNotice] {
    var tracker = StreamActivityTracker()
    return events.compactMap { kind, name, seconds in
      tracker.handle(ServiceEvent(kind: kind, name: name), now: start.addingTimeInterval(seconds))
    }
  }

  @Test func oneStreamGivesOneStartAndOneEnd() {
    #expect(notices([
      (.streamStarted, "Safari", 0), (.clientConnected, "iPad", 1), (.streamStarted, "Safari", 2),
      (.streamPaused, "Safari", 62), (.streamPaused, "Safari", 63), (.streamStopped, "Safari", 70),
    ]) == [.started(device: "iPad", app: "Safari"), .ended(devices: ["iPad"], seconds: 60)])
  }

  @Test func resumingNotifiesAgainAndStillNamesTheApp() {
    #expect(notices([
      (.streamStarted, "Desktop", 0), (.clientConnected, "iPad", 0), (.streamPaused, "Desktop", 10),
      (.clientConnected, "iPad", 100), (.streamPaused, "Desktop", 105),
    ]) == [
      .started(device: "iPad", app: "Desktop"), .ended(devices: ["iPad"], seconds: 10),
      .started(device: "iPad", app: "Desktop"), .ended(devices: ["iPad"], seconds: 5),
    ])
  }

  @Test func severalDevicesEndTogether() {
    #expect(notices([
      (.streamStarted, "Desktop", 0), (.clientConnected, "iPad", 0), (.clientConnected, "Phone", 30),
      (.clientConnected, "iPad", 40), (.streamStopped, "Desktop", 90),
    ]) == [
      .started(device: "iPad", app: "Desktop"), .started(device: "Phone", app: "Desktop"),
      .started(device: "iPad", app: "Desktop"), .ended(devices: ["iPad", "Phone"], seconds: 90),
    ])
  }

  @Test func nothingIsSaidWithoutADevice() {
    #expect(notices([
      (.streamStopped, "Desktop", 0), (.streamPaused, "Desktop", 1), (.paired, "iPad", 2),
      (.pinRequired, "iPad", 3), (.launchError, "", 4),
    ]).isEmpty)
  }

  @Test func textLeavesOutWhatIsUnknown() {
    #expect(PairingNotifier.text(for: .started(device: "iPad", app: "Safari")) == ("iPad started streaming", "Streaming Safari"))
    #expect(PairingNotifier.text(for: .started(device: "", app: "")) == ("A device started streaming", ""))
    let ended = PairingNotifier.text(for: .ended(devices: ["iPad", "Phone"], seconds: 60))
    #expect(ended.title == "Streaming ended")
    #expect(ended.body == "iPad · Phone · " + Formatting.duration(60))
  }
}
