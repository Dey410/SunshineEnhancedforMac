import Darwin
import Foundation
import Testing

@testable import HostKit

/// Splits routing messages by their lengths, as the service's parser does.
/// - Returns: How many messages the dump holds, or nil when one is cut short or of another version.
func routingMessageCount(_ dump: Data) -> Int? {
  let bytes = [UInt8](dump)
  var offset = 0
  var count = 0
  while offset < bytes.count {
    guard offset + MemoryLayout<rt_msghdr>.size <= bytes.count else {
      return nil
    }
    let length = Int(bytes[offset]) | Int(bytes[offset + 1]) << 8
    guard length >= MemoryLayout<rt_msghdr>.size, offset + length <= bytes.count,
          Int32(bytes[offset + 2]) == RTM_VERSION
    else {
      return nil
    }
    offset += length
    count += 1
  }
  return count
}

@Suite struct RoutingTableTests {
  @Test func readsWholeRoutingMessages() throws {
    let dump = RoutingTable.read()
    let count = try #require(routingMessageCount(dump))
    #expect(count > 0, "this Mac has at least its loopback routes")
  }

  @Test func unreadableTableIsEmpty() {
    // No such routing table operation.
    #expect(RoutingTable.dump(family: AF_INET, operation: 999, flags: 0).isEmpty)
  }
}
