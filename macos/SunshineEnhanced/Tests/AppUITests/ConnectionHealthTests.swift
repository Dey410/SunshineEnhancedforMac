import Foundation
import HostKit
import Testing

@testable import AppUI

@Suite struct ConnectionHealthTests {
  private func point(_ seconds: Double, idr: Int = 0, losses: Int = 0, invalidations: Int = 0) -> SessionSample {
    SessionSample(timestamp: Date(timeIntervalSince1970: seconds), actualFps: 120, actualBitrateKbps: 8000,
                  clientReportedLosses: losses, idrRequests: idr, refInvalidations: invalidations)
  }

  private func stream(_ path: String, address: String = "10.0.0.5") -> ActiveSession {
    ActiveSession(uuid: "s", clientName: "iPad", appName: "", width: 0, height: 0, targetFps: 120, codec: "",
                  uptimeSeconds: 0, actualFps: 0, actualBitrateKbps: 0, connectionPath: path, clientAddress: address)
  }

  private let good = PingResult(sent: 60, roundTrips: [Double](repeating: 3, count: 60))
  private let poor = PingResult(sent: 60, roundTrips: [Double](repeating: 3, count: 53) + [151])
  private let silent = PingResult(sent: 60, roundTrips: [])

  private func diagnose(_ path: String?, recent: Int = 0, router: PingResult? = nil, device: PingResult? = nil,
                        checked: Bool = true, usbOn: Bool = false) -> ConnectionDiagnosis {
    ConnectionDiagnosis(path: path, device: "iPad", health: ConnectionHealth(recent: recent, total: recent),
                        check: checked ? LinkCheck(date: Date(), streamID: "s", router: router, device: device) : nil,
                        usesWiFi: false, usbOn: usbOn)
  }

  @Test func onlyTheLastMinuteWarns() {
    let before = ConnectionHealth([point(0), point(2, idr: 40), point(70, idr: 40), point(72, idr: 41)])
    #expect(before == ConnectionHealth(recent: 1, total: 41) && !before.isUnstable)
    let now = ConnectionHealth([point(0, idr: 4), point(30, idr: 6), point(58, idr: 7)])
    #expect(now == ConnectionHealth(recent: 3, total: 7) && now.isUnstable)
    // Counters that start over don't make a negative number, and no samples say nothing.
    #expect(ConnectionHealth([point(0, idr: 9), point(2, idr: 1)]).recent == 0)
    #expect(ConnectionHealth([]) == ConnectionHealth())
  }

  @Test func aLossThatIsReportedAndAskedAboutCountsOnce() {
    #expect(point(0, idr: 5, losses: 5).interruptions == 5)
    // Frames that vanished whole are only asked about, and not every device asks the same way.
    #expect(point(0, idr: 8, losses: 2).interruptions == 8)
    #expect(point(0, idr: 1, losses: 2, invalidations: 6).interruptions == 7)
  }

  @Test func theDiagnosisNamesThePartThatBreaks() {
    let idle = diagnose(nil, checked: false)
    #expect(idle.level == .idle && diagnose(nil, router: good).level == .idle)
    #expect(diagnose("neighbor", recent: 2, checked: false).level == .good)

    let unchecked = diagnose("neighbor", recent: 9, checked: false)
    #expect(unchecked.level == .problem && unchecked.cableHelps && unchecked.title == ConnectionHealth.title(path: "neighbor"))

    let wifi = diagnose("neighbor", recent: 9, router: good, device: poor)
    #expect(wifi.level == .problem && wifi.title.contains("iPad") && wifi.detail.contains("151") && wifi.detail.contains("6") && wifi.cableHelps)
    // A router that ignores pings can't be called fine.
    #expect(diagnose("neighbor", recent: 9, router: silent, device: poor).title != wifi.title)
    // The pings find trouble the stream hasn't run into yet.
    #expect(diagnose("neighbor", router: good, device: poor).level == .problem)

    // Trouble before the router reaches the device too, so it comes first.
    let router = diagnose("neighbor", recent: 9, router: poor, device: poor)
    #expect(router.level == .problem && router.title != wifi.title && !router.cableHelps)
    #expect(diagnose(nil, router: poor).title == router.title)
    // A stream over USB doesn't go through the router.
    #expect(diagnose("usb", router: poor).level == .good)

    let remote = diagnose("router", recent: 9, router: good, device: poor)
    #expect(remote.level == .problem && !remote.cableHelps)
    #expect(diagnose("neighbor", recent: 9, router: good, device: good).detail != unchecked.detail)
  }

  @Test func onlyTheDeviceItselfIsPinged() {
    func address(_ path: String, _ address: String) -> String? {
      LinkCheck.deviceAddress(of: stream(path, address: address), router: "10.0.0.1")
    }
    #expect(address("neighbor", "::ffff:10.0.0.5") == "::ffff:10.0.0.5")
    #expect(address("router", "100.64.0.9") == "100.64.0.9")
    // The router stands in for a device it forwards, and a cable's stream ends on this Mac.
    #expect(address("router", "10.0.0.1") == nil && address("router", "::ffff:10.0.0.1") == nil)
    #expect(address("usb", "127.0.0.1") == nil && address("neighbor", "") == nil && address("", "10.0.0.5") == nil)
  }
}
