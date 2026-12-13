import Darwin
import Foundation

/// What came back from a run of pings to one address.
public struct PingResult: Equatable, Sendable {
  public var sent: Int
  /// The time each answered ping took, in milliseconds.
  public var roundTrips: [Double]

  public init(sent: Int, roundTrips: [Double]) {
    self.sent = sent
    self.roundTrips = roundTrips
  }

  public var lost: Int { max(0, sent - roundTrips.count) }
  public var slowest: Double { roundTrips.max() ?? 0 }
  /// Whether anything answered. Some routers and devices ignore pings, which says nothing about the link.
  public var answered: Bool { !roundTrips.isEmpty }

  /// The share of pings that got no answer, from 0 to 1.
  public var loss: Double { sent == 0 ? 0 : Double(lost) / Double(sent) }

  /// Whether the link drops packets or keeps holding them back. One lost or late ping is normal.
  public var isPoor: Bool {
    guard answered else { return false }
    if lost >= 2, loss >= 0.02 { return true }
    let sorted = roundTrips.sorted()
    let late = sorted[sorted.count / 2] + 30
    return roundTrips.count { $0 > late } >= max(3, roundTrips.count / 20)
  }
}

/// Pings the router and a streaming device, to tell which part of the way between them loses
/// packets. Runs only when the user asks for a check.
public enum LinkProbe {
  /// - Parameters:
  ///   - address: A numeric IPv4 or IPv6 address.
  ///   - count: How many pings to send.
  ///   - interval: The time between two pings.
  ///   - patience: How long to wait for answers after the last one.
  /// - Returns: The result, or nil if not one ping could be sent.
  public static func ping(_ address: String, count: Int = 60, interval: Duration = .milliseconds(100),
                          patience: Duration = .seconds(1)) async -> PingResult? {
    await withCheckedContinuation { continuation in
      DispatchQueue.global(qos: .userInitiated).async {
        continuation.resume(returning: run(address, count: count, interval: interval, patience: patience))
      }
    }
  }

  private static func run(_ address: String, count: Int, interval: Duration, patience: Duration) -> PingResult? {
    var hints = addrinfo()
    hints.ai_flags = AI_NUMERICHOST
    hints.ai_socktype = SOCK_DGRAM
    var found: UnsafeMutablePointer<addrinfo>?
    guard getaddrinfo(plain(address), nil, &hints, &found) == 0, let found else { return nil }
    defer { freeaddrinfo(found) }
    let isIPv6 = found.pointee.ai_family == AF_INET6
    // A datagram socket sends echo requests without the rights a raw one needs.
    let descriptor = socket(found.pointee.ai_family, SOCK_DGRAM, isIPv6 ? IPPROTO_ICMPV6 : IPPROTO_ICMP)
    guard descriptor >= 0 else { return nil }
    defer { close(descriptor) }
    guard connect(descriptor, found.pointee.ai_addr, found.pointee.ai_addrlen) == 0 else { return nil }

    let token = (0..<8).map { _ in UInt8.random(in: 0...255) }
    let clock = ContinuousClock()
    let start = clock.now
    var sentAt: [ContinuousClock.Instant] = []
    var roundTrips: [Int: Double] = [:]
    var reached = false
    var buffer = [UInt8](repeating: 0, count: 1500)

    while true {
      let now = clock.now
      let next = start + interval * sentAt.count
      if sentAt.count < count, now >= next {
        let packet = echoRequest(sequence: UInt16(truncatingIfNeeded: sentAt.count), token: token, isIPv6: isIPv6)
        sentAt.append(clock.now)
        if send(descriptor, packet, packet.count, 0) == packet.count { reached = true }
        continue
      }
      if roundTrips.count == count { break }
      let deadline = sentAt.count < count ? next : sentAt[count - 1] + patience
      guard now < deadline else { break }

      var wait = pollfd(fd: descriptor, events: Int16(POLLIN), revents: 0)
      let milliseconds = Int32(((deadline - now) / .milliseconds(1)).rounded(.up))
      guard poll(&wait, 1, milliseconds) > 0 else { continue }
      let length = recv(descriptor, &buffer, buffer.count, 0)
      // An error, such as an unreachable network, is reported once and cleared.
      guard length > 0 else { continue }
      if let sequence = replySequence(buffer[0..<length], token: token, isIPv6: isIPv6), sequence < sentAt.count,
         roundTrips[sequence] == nil {
        roundTrips[sequence] = (clock.now - sentAt[sequence]) / .milliseconds(1)
      }
    }
    guard reached else { return nil }
    return PingResult(sent: sentAt.count, roundTrips: roundTrips.sorted { $0.key < $1.key }.map(\.value))
  }

  /// The address without the IPv6 form the service may give an IPv4 one.
  public static func plain(_ address: String) -> String {
    address.lowercased().hasPrefix("::ffff:") && address.contains(".") ? String(address.dropFirst(7)) : address
  }

  /// An echo request that carries `token`, which tells its answers from those to other programs.
  static func echoRequest(sequence: UInt16, token: [UInt8], isIPv6: Bool) -> [UInt8] {
    var packet: [UInt8] = [isIPv6 ? 128 : 8, 0, 0, 0, 0, 0, UInt8(sequence >> 8), UInt8(sequence & 0xff)] + token
    // The kernel fills in the checksum of ICMPv6 only.
    if !isIPv6 {
      let sum = checksum(packet)
      packet[2] = UInt8(sum >> 8)
      packet[3] = UInt8(sum & 0xff)
    }
    return packet
  }

  /// The sequence number of an echo reply to this run, or nil for any other packet.
  static func replySequence(_ data: ArraySlice<UInt8>, token: [UInt8], isIPv6: Bool) -> Int? {
    var reply = data
    // macOS hands over IPv4 replies with their IP header.
    if !isIPv6, let first = reply.first, first >> 4 == 4 {
      reply = reply.dropFirst(Int(first & 0x0f) * 4)
    }
    let bytes = Array(reply)
    guard bytes.count >= 8 + token.count, bytes[0] == (isIPv6 ? 129 : 0),
          Array(bytes[8..<(8 + token.count)]) == token else { return nil }
    return Int(bytes[6]) << 8 | Int(bytes[7])
  }

  static func checksum(_ bytes: [UInt8]) -> UInt16 {
    var sum: UInt32 = 0
    for index in stride(from: 0, to: bytes.count, by: 2) {
      sum += UInt32(bytes[index]) << 8 | UInt32(index + 1 < bytes.count ? bytes[index + 1] : 0)
    }
    while sum >> 16 != 0 { sum = (sum & 0xffff) + (sum >> 16) }
    return ~UInt16(sum)
  }
}
