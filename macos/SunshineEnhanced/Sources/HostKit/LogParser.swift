import Foundation

/// A parsed entry from Sunshine Enhanced's log file (`GET /api/logs`).
public struct LogEntry: Equatable, Sendable, Identifiable {
  /// Severity level reported by Sunshine Enhanced's Boost.Log formatter.
  public enum Level: Int, Comparable, CaseIterable, Sendable {
    case verbose = 0
    case debug = 1
    case info = 2
    case warning = 3
    case error = 4
    case fatal = 5

    public static func < (lhs: Level, rhs: Level) -> Bool {
      lhs.rawValue < rhs.rawValue
    }

    /// Short uppercase badge label for the console table.
    public var badge: String {
      switch self {
      case .verbose: "VERB"
      case .debug: "DEBUG"
      case .info: "INFO"
      case .warning: "WARN"
      case .error: "ERROR"
      case .fatal: "FATAL"
      }
    }

    init?(prefix: Substring) {
      switch prefix.lowercased() {
      case "verbose": self = .verbose
      case "debug": self = .debug
      case "info": self = .info
      case "warning", "warn": self = .warning
      case "error": self = .error
      case "fatal": self = .fatal
      default: return nil
      }
    }
  }

  public let id: Int
  /// Time portion (`HH:mm:ss.SSS`) extracted from the timestamp, or empty for unformatted lines.
  public let time: String
  /// Full timestamp (`YYYY-MM-DD HH:mm:ss.SSS`), if present.
  public let fullTimestamp: String
  public let level: Level
  public var message: String

  public init(id: Int, time: String, fullTimestamp: String = "", level: Level, message: String) {
    self.id = id
    self.time = time
    self.fullTimestamp = fullTimestamp
    self.level = level
    self.message = message
  }

  /// Raw line representation for copying to the clipboard.
  public var rawLine: String {
    if fullTimestamp.isEmpty {
      return message
    }
    return "[\(fullTimestamp)]: \(level.badge): \(message)"
  }
}

/// Parses Sunshine Enhanced's Boost.Log output (`[YYYY-MM-DD HH:mm:ss.SSS]: Level: message`), folding
/// continuation lines (stack traces, multiline dumps) onto the preceding entry.
public enum LogParser {
  public static func parse(_ text: String) -> [LogEntry] {
    var entries: [LogEntry] = []
    var nextID = 0

    for rawLine in text.split(omittingEmptySubsequences: false, whereSeparator: \.isNewline) {
      if rawLine.isEmpty {
        continue
      }
      if let parsed = parseFormattedLine(rawLine, id: nextID) {
        entries.append(parsed)
        nextID += 1
      } else if !entries.isEmpty {
        entries[entries.count - 1].message.append("\n")
        entries[entries.count - 1].message.append(String(rawLine))
      } else {
        entries.append(LogEntry(id: nextID, time: "", fullTimestamp: "", level: .info, message: String(rawLine)))
        nextID += 1
      }
    }
    return entries
  }

  private static func parseFormattedLine(_ line: Substring, id: Int) -> LogEntry? {
    guard line.first == "[", let closeBracket = line.firstIndex(of: "]") else {
      return nil
    }
    let timestamp = line[line.index(after: line.startIndex)..<closeBracket]
    let afterBracket = line[line.index(after: closeBracket)...]
    guard afterBracket.hasPrefix(": ") else {
      return nil
    }
    let rest = afterBracket.dropFirst(2)
    guard let colon = rest.firstIndex(of: ":") else {
      return nil
    }
    let prefix = rest[..<colon]
    let level = LogEntry.Level(prefix: prefix) ?? .info
    let afterColon = rest[rest.index(after: colon)...]
    let message = afterColon.first == " " ? afterColon.dropFirst() : afterColon
    let time: String
    if let space = timestamp.lastIndex(of: " ") {
      time = String(timestamp[timestamp.index(after: space)...])
    } else {
      time = String(timestamp)
    }
    return LogEntry(id: id, time: time, fullTimestamp: String(timestamp), level: level, message: String(message))
  }
}
