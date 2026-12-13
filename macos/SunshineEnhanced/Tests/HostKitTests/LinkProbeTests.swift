import Foundation
import Testing

@testable import HostKit

@Suite struct LinkProbeTests {
  private let token: [UInt8] = [1, 2, 3, 4, 5, 6, 7, 8]

  @Test func requestsCarryAValidChecksum() {
    let packet = LinkProbe.echoRequest(sequence: 0x0102, token: token, isIPv6: false)
    #expect(packet[0] == 8 && packet[6] == 1 && packet[7] == 2)
    // A packet with its checksum in place sums to zero.
    #expect(LinkProbe.checksum(packet) == 0)
    let v6 = LinkProbe.echoRequest(sequence: 1, token: token, isIPv6: true)
    #expect(v6[0] == 128 && v6[2] == 0 && v6[3] == 0)
  }

  @Test func onlyAnswersToThisRunCount() {
    var reply = LinkProbe.echoRequest(sequence: 258, token: token, isIPv6: false)
    // An echo of the request itself isn't an answer.
    #expect(LinkProbe.replySequence(reply[...], token: token, isIPv6: false) == nil)
    reply[0] = 0
    #expect(LinkProbe.replySequence(reply[...], token: token, isIPv6: false) == 258)
    #expect(LinkProbe.replySequence(reply[...], token: token.reversed(), isIPv6: false) == nil)
    // IPv4 answers arrive behind a header of 20 bytes or more.
    let header = [0x46] + [UInt8](repeating: 0, count: 23)
    #expect(LinkProbe.replySequence((header + reply)[...], token: token, isIPv6: false) == 258)
    #expect(LinkProbe.replySequence(reply[..<7], token: token, isIPv6: false) == nil)
    #expect(LinkProbe.replySequence([], token: token, isIPv6: true) == nil)
  }

  @Test func oneLostOrLatePingIsNormal() {
    let steady = [Double](repeating: 3, count: 60)
    #expect(!PingResult(sent: 60, roundTrips: steady).isPoor)
    #expect(!PingResult(sent: 60, roundTrips: Array(steady.dropLast()) ).isPoor)
    #expect(!PingResult(sent: 60, roundTrips: steady.dropLast() + [90]).isPoor)
    // Two lost, or several held back, aren't.
    #expect(PingResult(sent: 60, roundTrips: Array(steady.dropLast(2))).isPoor)
    #expect(PingResult(sent: 60, roundTrips: steady.dropLast(4) + [70, 85, 90, 60]).isPoor)
    // A far device is slow for every ping: that's distance, not trouble.
    #expect(!PingResult(sent: 60, roundTrips: [Double](repeating: 140, count: 60)).isPoor)
    // Nothing at all came back: whatever is there doesn't answer pings.
    let silent = PingResult(sent: 60, roundTrips: [])
    #expect(!silent.answered && !silent.isPoor && silent.loss == 1)
  }

  @Test func addressesLoseTheirMappedForm() {
    #expect(LinkProbe.plain("::ffff:10.0.0.5") == "10.0.0.5")
    #expect(LinkProbe.plain("::FFFF:10.0.0.5") == "10.0.0.5")
    #expect(LinkProbe.plain("2408:8207::5") == "2408:8207::5")
    #expect(LinkProbe.plain("10.0.0.5") == "10.0.0.5")
  }

  @Test func thisMacAnswersItself() async throws {
    for address in ["127.0.0.1", "::ffff:127.0.0.1", "::1"] {
      let result = try #require(await LinkProbe.ping(address, count: 5, interval: .milliseconds(5)))
      #expect(result.sent == 5 && result.lost == 0 && result.slowest < 1000)
    }
    #expect(await LinkProbe.ping("router.local", count: 1) == nil)
  }
}
