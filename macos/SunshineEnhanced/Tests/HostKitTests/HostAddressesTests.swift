import Foundation
import Testing

@testable import HostKit

@Suite struct HostAddressesTests {
  @Test func lanAddressSkipsLoopbackAndSelfAssigned() {
    #expect(HostAddresses.pickIPv4(["127.0.0.1", "169.254.3.4", "192.168.1.20", "10.0.0.2"]) == "192.168.1.20")
    #expect(HostAddresses.pickIPv4(["not an address", "10.0.0.2"]) == "10.0.0.2")
    #expect(HostAddresses.pickIPv4(["169.254.3.4"]) == nil)
    #expect(HostAddresses.pickIPv4([]) == nil)
  }

  @Test(arguments: [
    ("2001:db8::20", true),
    ("2409:8a00:1:2::5", true),
    ("3fff::1", true),
    ("2001:db8::20%en0", true),
    ("fe80::1", false),
    ("fd03:c850::1", false),
    ("::1", false),
    ("ff02::1", false),
    ("192.168.1.20", false),
    ("garbage", false),
  ])
  func globalUnicastRange(address: String, global: Bool) {
    #expect(HostAddresses.isGlobalUnicast(address) == global)
  }

  @Test func ipv6PicksAStableGlobalAddress() {
    // As in State:/Network/Interface/en0/IPv6: link-local, ULA, a temporary address, then stable ones.
    #expect(HostAddresses.pickIPv6(addresses: ["fe80::1", "fd03::2", "2001:db8::aa", "2001:db8::abcd", "2001:db8::dc"],
                                   flags: [0x400, 0x440, 0xc0, 0x440, 0x100]) == "2001:db8::abcd")
  }

  @Test(arguments: [0x02, 0x04, 0x08, 0x10, 0x80])
  func unusableAddressesAreSkipped(flag: Int) {
    #expect(HostAddresses.pickIPv6(addresses: ["2001:db8::1", "2001:db8::2"], flags: [flag, 0x100]) == "2001:db8::2")
  }

  @Test func addressesWithoutFlagsCount() {
    #expect(HostAddresses.pickIPv6(addresses: ["2001:db8::1"], flags: []) == "2001:db8::1")
    #expect(HostAddresses.pickIPv6(addresses: ["fd00::1"], flags: [0]) == nil)
  }

  @Test func currentAddressesAreWellFormed() {
    let addresses = HostAddresses.current()
    if let lan = addresses.lanIPv4 {
      #expect(HostAddresses.pickIPv4([lan]) == lan)
    }
    if let global = addresses.globalIPv6 {
      #expect(HostAddresses.isGlobalUnicast(global))
    }
  }

  @Test(arguments: [
    ("en0", false), ("en1", false), ("en8", false),
    ("utun0", true), ("utun5", true), ("tun0", true), ("tap0", true),
    ("lo0", true), ("awdl0", true), ("llw0", true), ("anpi0", true),
    ("bridge100", true), ("ppp0", true), ("ipsec0", true),
  ])
  func virtualInterfacesAreSkipped(interfaceName: String, skipped: Bool) {
    #expect(HostAddresses.isVirtualInterface(interfaceName) == skipped)
  }
}

@Suite struct InstancePolicyTests {
  private let label = "io.github.Dey410.sunshine-enhanced"

  @Test func roleComesFromLaunchd() {
    #expect(LaunchRole.detect(environment: ["XPC_SERVICE_NAME": label], arguments: [], agentLabel: label) == .loginAgent)
    #expect(LaunchRole.detect(environment: ["XPC_SERVICE_NAME": "application.\(label).123"],
                              arguments: [], agentLabel: label) == .normal)
    #expect(LaunchRole.detect(environment: [:], arguments: ["app", LaunchRole.replacementArgument],
                              agentLabel: label) == .replacement)
    #expect(LaunchRole.detect(environment: [:], arguments: ["app"], agentLabel: label) == .normal)
  }

  @Test func onlyOneCopyRunsTheService() {
    #expect(StartupDecision.decide(role: .loginAgent, otherInstance: 42, opensAtLogin: true) == .takeOver(42))
    #expect(StartupDecision.decide(role: .replacement, otherInstance: 42, opensAtLogin: false) == .takeOver(42))
    #expect(StartupDecision.decide(role: .normal, otherInstance: 42, opensAtLogin: true) == .showOtherAndQuit(42))
    #expect(StartupDecision.decide(role: .normal, otherInstance: 42, opensAtLogin: false) == .showOtherAndQuit(42))
  }

  @Test func aLoneCopyRunsUnlessTheLoginAgentShould() {
    #expect(StartupDecision.decide(role: .normal, otherInstance: nil, opensAtLogin: true) == .deferToLoginAgent)
    #expect(StartupDecision.decide(role: .normal, otherInstance: nil, opensAtLogin: false) == .run)
    #expect(StartupDecision.decide(role: .loginAgent, otherInstance: nil, opensAtLogin: true) == .run)
    #expect(StartupDecision.decide(role: .replacement, otherInstance: nil, opensAtLogin: false) == .run)
  }

  @Test func serviceDoesntActAsTheLoginAgent() {
    #expect(serviceEnvironment(from: ["XPC_SERVICE_NAME": label, "HOME": "/Users/me"]) == ["HOME": "/Users/me"])
    #expect(serviceEnvironment(from: [:]) == [:])
  }
}
