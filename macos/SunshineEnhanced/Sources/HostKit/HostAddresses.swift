import Darwin
import Foundation
import SystemConfiguration

/// The addresses a device can reach this Mac at, as shown on Home.
public struct HostAddresses: Equatable, Sendable {
  /// The Mac's IPv4 address on its network, or nil.
  public var lanIPv4: String?
  /// A stable global IPv6 address, which reaches the Mac from outside its network; nil when it has none.
  public var globalIPv6: String?
  /// The router of the Mac's network, or nil.
  public var router: String?
  /// Whether the Mac is on that network over Wi-Fi rather than a cable.
  public var usesWiFi: Bool

  public init(lanIPv4: String? = nil, globalIPv6: String? = nil, router: String? = nil, usesWiFi: Bool = false) {
    self.lanIPv4 = lanIPv4
    self.globalIPv6 = globalIPv6
    self.router = router
    self.usesWiFi = usesWiFi
  }

  /// The addresses of the interface macOS routes through, from the network configuration.
  /// When a VPN or proxy tunnel owns the primary route (`utun*`, `ppp*`, etc.), LAN IPv4 falls back
  /// to active physical interfaces (`en*`) so clients still see a reachable local address.
  public static func current() -> HostAddresses {
    guard let store = SCDynamicStoreCreate(nil, "SunshineEnhanced" as CFString, nil, nil) else {
      return HostAddresses()
    }
    func value(_ key: String) -> [String: Any]? {
      SCDynamicStoreCopyValue(store, key as CFString) as? [String: Any]
    }
    var addresses = HostAddresses()
    var lanInterface: String?
    if let primary = value("State:/Network/Global/IPv4")?["PrimaryInterface"] as? String {
      if !isVirtualInterface(primary) {
        addresses.lanIPv4 = pickIPv4(value("State:/Network/Interface/\(primary)/IPv4")?["Addresses"] as? [String] ?? [])
        lanInterface = primary
      }
    }
    if addresses.lanIPv4 == nil {
      let interfaces = (value("State:/Network/Interface")?["Interfaces"] as? [String] ?? [])
        .filter { !isVirtualInterface($0) }
        .sorted { lhs, rhs in
          let lhsEn = lhs.hasPrefix("en")
          let rhsEn = rhs.hasPrefix("en")
          if lhsEn != rhsEn { return lhsEn }
          return lhs < rhs
        }
      for iface in interfaces {
        if let ip = pickIPv4(value("State:/Network/Interface/\(iface)/IPv4")?["Addresses"] as? [String] ?? []) {
          addresses.lanIPv4 = ip
          lanInterface = iface
          break
        }
      }
    }
    if let lanInterface {
      // The service's own entry: the global one names a VPN's router while one is on.
      let services = SCDynamicStoreCopyMultiple(store, nil, ["State:/Network/Service/[^/]+/IPv4"] as CFArray)
        as? [String: [String: Any]] ?? [:]
      addresses.router = services.values.first { $0["InterfaceName"] as? String == lanInterface }?["Router"] as? String
      addresses.usesWiFi = value("State:/Network/Interface/\(lanInterface)/AirPort") != nil
    }
    if let interface = value("State:/Network/Global/IPv6")?["PrimaryInterface"] as? String,
       let state = value("State:/Network/Interface/\(interface)/IPv6") {
      addresses.globalIPv6 = pickIPv6(addresses: state["Addresses"] as? [String] ?? [],
                                      flags: state["Flags"] as? [Int] ?? [])
    }
    return addresses
  }

  /// Whether an interface name belongs to a virtual tunnel or loopback rather than a LAN adapter.
  public static func isVirtualInterface(_ name: String) -> Bool {
    let prefixes = ["utun", "tun", "tap", "ppp", "ipsec", "lo", "awdl", "llw", "anpi", "bridge"]
    return prefixes.contains { name.hasPrefix($0) }
  }

  /// The first IPv4 address that isn't loopback or self-assigned.
  static func pickIPv4(_ addresses: [String]) -> String? {
    addresses.first { address in
      var parsed = in_addr()
      guard inet_pton(AF_INET, address, &parsed) == 1 else {
        return false
      }
      let first = UInt32(bigEndian: parsed.s_addr) >> 24
      let second = (UInt32(bigEndian: parsed.s_addr) >> 16) & 0xff
      return first != 127 && !(first == 169 && second == 254)
    }
  }

  /// Address flags from netinet6/in6_var.h that rule an address out: tentative, duplicated,
  /// detached, deprecated, and temporary (privacy addresses change, so a device can't keep one).
  static let unusableIPv6Flags = 0x0002 | 0x0004 | 0x0008 | 0x0010 | 0x0080

  /// The first global unicast address whose flags allow it.
  /// - Parameters:
  ///   - addresses: The interface's IPv6 addresses.
  ///   - flags: Each address's IN6_IFF flags, in the same order.
  static func pickIPv6(addresses: [String], flags: [Int]) -> String? {
    for (index, address) in addresses.enumerated() {
      let addressFlags = index < flags.count ? flags[index] : 0
      if addressFlags & unusableIPv6Flags == 0, isGlobalUnicast(address) {
        return address
      }
    }
    return nil
  }

  /// Whether an IPv6 address is in 2000::/3, the global unicast range.
  static func isGlobalUnicast(_ address: String) -> Bool {
    var parsed = in6_addr()
    let withoutZone = address.split(separator: "%", maxSplits: 1).first.map(String.init) ?? address
    guard inet_pton(AF_INET6, withoutZone, &parsed) == 1 else {
      return false
    }
    return parsed.__u6_addr.__u6_addr8.0 & 0xe0 == 0x20
  }
}
