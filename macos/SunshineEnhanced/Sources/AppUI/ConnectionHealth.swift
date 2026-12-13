import HostKit
import SwiftUI

/// How well a device receives its stream, from what it told the service over the last minute.
struct ConnectionHealth: Equatable {
  static let window: TimeInterval = 60
  /// Interruptions a minute that count as a problem. One or two belong to any stream over Wi-Fi.
  static let unstableCount = 3

  /// Interruptions in the last minute, and since the stream began.
  var recent = 0
  var total = 0

  var isUnstable: Bool { recent >= Self.unstableCount }

  init(recent: Int = 0, total: Int = 0) {
    self.recent = recent
    self.total = total
  }

  init(_ samples: [SessionSample]) {
    guard let last = samples.last,
          let baseline = samples.first(where: { last.timestamp.timeIntervalSince($0.timestamp) <= Self.window })
    else { return }
    recent = max(0, last.interruptions - baseline.interruptions)
    total = last.interruptions
  }

  /// The problem's name for a stream over this connection.
  static func title(path: String) -> String {
    switch path {
    case "neighbor": String(localized: "Unstable Wi-Fi")
    case "usb": String(localized: "Unstable USB connection")
    case "router", "beyond_network": String(localized: "Unstable remote connection")
    default: String(localized: "Unstable connection")
    }
  }

  var summary: String {
    switch recent {
    case 0: String(localized: "The picture wasn't interrupted in the last minute.")
    case 1..<Self.unstableCount: String(localized: "The picture was interrupted \(recent) times in the last minute, which is normal.")
    default: String(localized: "The picture was interrupted \(recent) times in the last minute.")
    }
  }
}

extension AppModel {
  func health(of stream: ActiveSession) -> ConnectionHealth {
    ConnectionHealth(samples[stream.uuid] ?? [])
  }

  /// The streaming device's name as the user gave it, or nil when it has none.
  func deviceName(of stream: ActiveSession) -> String? {
    let uuid = Self.clientUUID(for: stream, among: clients)
    let name = clients.first { $0.uuid == uuid }?.name ?? stream.clientName
    return name.isEmpty ? nil : name
  }
}

/// What a check found on both parts of the way to a device.
struct LinkCheck: Equatable {
  /// A result says little about the connection after this long: trouble comes and goes.
  static let lifetime: TimeInterval = 180

  var date: Date
  /// The stream `device` belongs to.
  var streamID: String?
  var router: PingResult?
  var device: PingResult?

  /// Ping the router and the device at the same time, so both see the same network.
  static func run(router: String?, stream: ActiveSession?) async -> LinkCheck {
    let address = stream.flatMap { deviceAddress(of: $0, router: router) }
    async let toRouter = ping(router)
    async let toDevice = ping(address)
    return await LinkCheck(date: Date(), streamID: stream?.uuid, router: toRouter, device: toDevice)
  }

  private static func ping(_ address: String?) async -> PingResult? {
    guard let address else { return nil }
    return await LinkProbe.ping(address)
  }

  /// Where the device itself answers, or nil when its stream comes through a cable's tunnel or from
  /// behind the router's own address.
  static func deviceAddress(of stream: ActiveSession, router: String?) -> String? {
    guard ["neighbor", "router", "beyond_network"].contains(stream.connectionPath), !stream.clientAddress.isEmpty,
          stream.clientAddress != router, !stream.clientAddress.hasSuffix(":\(router ?? "-")") else { return nil }
    return stream.clientAddress
  }
}

/// What to tell the user about the connection: whether it holds, and if not, where it breaks.
struct ConnectionDiagnosis: Equatable {
  enum Level { case idle, good, problem }

  var level: Level
  var title: String
  /// What was found, then what to do about it, a line each.
  var detail: String
  /// Whether a USB cable would get around the problem.
  var cableHelps = false

  /// - Parameters:
  ///   - path: How the stream reaches the device, or nil without a stream.
  ///   - check: The latest check, if it's recent enough to count.
  init(path: String?, device: String, health: ConnectionHealth, check: LinkCheck?, usesWiFi: Bool, usbOn: Bool) {
    if let router = check?.router, router.isPoor, path != "usb" {
      level = .problem
      title = String(localized: "The problem is between this Mac and the router")
      detail = Self.measured(router) + "\n" + (usesWiFi
        ? String(localized: "Move this Mac closer to the router, or connect it with a cable.")
        : String(localized: "Try another network cable or another port on the router."))
      return
    }
    guard let path else {
      level = .idle
      title = String(localized: "No device is streaming")
      detail = check?.router?.answered == true
        ? String(localized: "The way to the router is fine. Start a stream to check the rest.")
        : String(localized: "While a device streams, this shows whether its picture is interrupted.")
      return
    }
    cableHelps = path == "neighbor"
    let cable = usbOn ? String(localized: "A USB cable gets around Wi-Fi altogether.")
      : String(localized: "USB streaming gets around Wi-Fi altogether. Turn it on in Network settings.")

    if let found = check?.device, found.isPoor {
      level = .problem
      let routerFine = check?.router?.answered == true
      if path == "neighbor" {
        title = routerFine ? String(localized: "The problem is the Wi-Fi between the router and \(device)")
          : String(localized: "The problem is the Wi-Fi to \(device)")
        detail = [Self.measured(found),
                  String(localized: "This is usually signal or interference, so a lower bitrate rarely helps. Move closer to the router, or turn off AirDrop and Handoff on the device."),
                  cable].joined(separator: "\n")
      } else {
        title = String(localized: "The problem is the network \(device) is on")
        detail = Self.measured(found) + "\n" + String(localized: "Try another Wi-Fi or mobile network there, or a lower bitrate.")
      }
    } else if health.isUnstable {
      level = .problem
      title = ConnectionHealth.title(path: path)
      let next: String
      switch path {
      case "usb": next = String(localized: "Plug the cable in again, or try another one.")
      case _ where check?.device?.answered == true:
        next = String(localized: "The check found no loss just now. Run it again while the picture stutters.")
      case _ where check != nil: next = path == "neighbor" ? cable : String(localized: "Try another Wi-Fi or mobile network there, or a lower bitrate.")
      default: next = String(localized: "Run a check to find out which part loses packets.")
      }
      detail = health.summary + "\n" + next
    } else {
      level = .good
      title = String(localized: "The connection is steady")
      detail = health.summary
      cableHelps = false
    }
  }

  private static func measured(_ result: PingResult) -> String {
    let slowest = Int(result.slowest.rounded(.up))
    return String(localized: "\(result.lost) of \(result.sent) test packets were lost, and the slowest took \(slowest) ms.")
  }
}
