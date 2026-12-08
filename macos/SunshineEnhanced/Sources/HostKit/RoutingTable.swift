import Darwin
import Foundation

/// This Mac's routing table, which the service reads to tell a client at home from one away
/// (src/platform/macos/connection_path.h).
///
/// macOS shows other devices' neighbor entries and hardware addresses only to code with Local Network
/// access, and it grants that access by the bundle's main executable: this app, not the service it
/// starts. So the service asks the app for the table, and the app answers with what it reads here.
public enum RoutingTable {
  /// The routes, then the IPv4 and IPv6 neighbors, as the routing messages sysctl returns.
  /// A part that can't be read is left out.
  public static func read() -> Data {
    dump(family: AF_UNSPEC, operation: NET_RT_DUMP, flags: 0)
      + dump(family: AF_INET, operation: NET_RT_FLAGS, flags: RTF_LLINFO)
      + dump(family: AF_INET6, operation: NET_RT_FLAGS, flags: RTF_LLINFO)
  }

  /// One sysctl routing table dump.
  static func dump(family: Int32, operation: Int32, flags: Int32) -> Data {
    var mib: [Int32] = [CTL_NET, PF_ROUTE, 0, family, operation, flags]
    // The table can grow between asking for its size and reading it.
    for _ in 0..<3 {
      var size = 0
      guard sysctl(&mib, u_int(mib.count), nil, &size, nil, 0) == 0 else {
        return Data()
      }
      var buffer = [UInt8](repeating: 0, count: size + size / 4 + 1024)
      size = buffer.count
      if sysctl(&mib, u_int(mib.count), &buffer, &size, nil, 0) == 0 {
        return Data(buffer[0..<size])
      }
      guard errno == ENOMEM else {
        return Data()
      }
    }
    return Data()
  }
}
