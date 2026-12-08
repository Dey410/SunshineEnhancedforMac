import Foundation

/// An event the service reports over the control socket: what its menu bar used to show.
public struct ServiceEvent: Equatable, Sendable {
  /// What happened.
  public enum Kind: String, Sendable, CaseIterable {
    case streamStarted = "stream_started"
    case streamPaused = "stream_paused"
    case streamStopped = "stream_stopped"
    case pinRequired = "pin_required"
    case paired
    case clientConnected = "client_connected"
    case launchError = "launch_error"
  }

  /// What happened.
  public let kind: Kind
  /// The app or device it concerns, or empty.
  public let name: String

  public init(kind: Kind, name: String) {
    self.kind = kind
    self.name = name
  }
}

/// One line the service sends over the control socket.
public enum ServiceMessage: Equatable, Sendable {
  /// Where the HTTPS API listens and which certificate it presents.
  case ready(httpsPort: UInt16, certSHA256: String)
  /// Something the user may want to know about.
  case event(ServiceEvent)

  /// Read one line, without its newline.
  /// - Returns: The message, or nil for anything malformed or of a type this app doesn't know,
  ///   so a newer service can add messages without breaking an older app.
  public static func decode(line: String) -> ServiceMessage? {
    guard let data = line.data(using: .utf8),
          let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
          let type = object["type"] as? String
    else {
      return nil
    }
    if type == "ready" {
      guard let port = object["https_port"] as? Int, (1...Int(UInt16.max)).contains(port),
            let fingerprint = object["cert_sha256"] as? String, isSHA256Hex(fingerprint)
      else {
        return nil
      }
      return .ready(httpsPort: UInt16(port), certSHA256: fingerprint.lowercased())
    }
    guard let kind = ServiceEvent.Kind(rawValue: type) else {
      return nil
    }
    return .event(ServiceEvent(kind: kind, name: object["name"] as? String ?? ""))
  }
}

/// The number of the service's request for this Mac's routing table, when a line is one.
///
/// The service asks because only the app can read the table in full (see RoutingTable). The app
/// answers the request itself, so it never reaches the rest of the app as a ServiceMessage.
public func routesRequestID(line: String) -> UInt64? {
  guard let data = line.data(using: .utf8),
        let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
        object["type"] as? String == "routes_request",
        let number = object["id"] as? NSNumber, CFGetTypeID(number) != CFBooleanGetTypeID(),
        let id = number as? UInt64
  else {
    return nil
  }
  return id
}

/// The app's answer to a routing table request.
/// - Parameters:
///   - id: The request's number.
///   - dump: The routing messages, as RoutingTable.read() returns them.
public func routesLine(id: UInt64, dump: Data) -> String {
  "{\"type\":\"routes\",\"id\":\(id),\"dump\":\"\(dump.base64EncodedString())\"}\n"
}

/// The first line the app sends: the token the service accepts from it.
public func tokenLine(_ token: String) -> String {
  "{\"token\":\"\(token)\"}\n"
}

/// A fresh token: 32 random bytes in lowercase hexadecimal.
public func makeToken() -> String {
  var generator = SystemRandomNumberGenerator()
  return (0..<32).map { _ in String(format: "%02x", UInt8.random(in: .min ... .max, using: &generator)) }.joined()
}

/// Whether a string is a SHA-256 digest in hexadecimal.
func isSHA256Hex(_ text: String) -> Bool {
  text.count == 64 && text.allSatisfy(\.isHexDigit)
}

/// Splits a byte stream into lines.
public struct LineSplitter: Sendable {
  /// The longest line kept; a longer one is dropped whole, so a stuck peer can't grow memory.
  public static let maxLineLength = 64 * 1024

  private var pending = Data()
  private var discarding = false

  public init() {}

  /// Add bytes as they arrive.
  /// - Returns: The lines they complete, without newlines. Invalid UTF-8 is replaced.
  public mutating func append(_ bytes: Data) -> [String] {
    var lines: [String] = []
    for byte in bytes {
      if byte == UInt8(ascii: "\n") {
        if !discarding {
          lines.append(String(decoding: pending, as: UTF8.self))
        }
        pending.removeAll(keepingCapacity: true)
        discarding = false
      } else if !discarding {
        pending.append(byte)
        if pending.count > Self.maxLineLength {
          pending.removeAll()
          discarding = true
        }
      }
    }
    return lines
  }
}
