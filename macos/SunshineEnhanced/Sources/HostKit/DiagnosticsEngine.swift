import Foundation
import Security

/// A local macOS `.app` bundle discovered for quick import into `apps.json`.
public struct DiscoveredMacApp: Equatable, Sendable, Identifiable {
  public var name: String
  public var bundleURL: URL
  public var bundleIdentifier: String

  public var id: String { bundleURL.path }

  /// Shell command suitable for `apps.json`'s `detached` list.
  public var launchCommand: String {
    let escaped = bundleURL.path.replacingOccurrences(of: "\"", with: "\\\"")
    return "open -a \"\(escaped)\""
  }

  public init(name: String, bundleURL: URL, bundleIdentifier: String = "") {
    self.name = name
    self.bundleURL = bundleURL
    self.bundleIdentifier = bundleIdentifier
  }
}

/// Scans standard macOS application directories (`/Applications`, `~/Applications`) for `.app` bundles.
public enum MacAppScanner {
  public static func scan(directories: [URL]? = nil) -> [DiscoveredMacApp] {
    let roots = directories ?? [
      URL(fileURLWithPath: "/Applications"),
      FileManager.default.homeDirectoryForCurrentUser.appending(path: "Applications"),
    ]
    let fm = FileManager.default
    var seen = Set<String>()
    var results: [DiscoveredMacApp] = []

    for root in roots {
      guard let entries = try? fm.contentsOfDirectory(
        at: root,
        includingPropertiesForKeys: [.isDirectoryKey],
        options: [.skipsHiddenFiles]
      ) else { continue }

      for url in entries where url.pathExtension == "app" {
        let resolved = url.standardizedFileURL
        guard seen.insert(resolved.path).inserted else { continue }
        let bundle = Bundle(url: resolved)
        let bundleID = bundle?.bundleIdentifier ?? ""
        if bundleID == "io.github.Dey410.sunshine-enhanced" || resolved.lastPathComponent.hasPrefix("Sunshine Enhanced") {
          continue
        }
        let displayName = (bundle?.object(forInfoDictionaryKey: "CFBundleDisplayName") as? String)
          ?? (bundle?.object(forInfoDictionaryKey: "CFBundleName") as? String)
          ?? resolved.deletingPathExtension().lastPathComponent
        let cleanName = displayName.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !cleanName.isEmpty else { continue }
        results.append(DiscoveredMacApp(name: cleanName, bundleURL: resolved, bundleIdentifier: bundleID))
      }
    }

    return results.sorted { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
  }
}

/// A single actionable issue extracted from local service logs by rule-based analysis.
public struct LogFinding: Equatable, Sendable, Identifiable {
  public enum Kind: String, CaseIterable, Equatable, Sendable {
    case encoderFailure
    case permissionDenied
    case virtualDisplay
    case portBind
    case audioCapture
    case networkLoss
  }

  public enum Severity: Equatable, Sendable {
    case error
    case warning
  }

  public enum Remediation: Equatable, Sendable {
    case openPrivacy
    case openDisplay
    case openAudio
    case openNetwork
    case openDesktop
    case restartService
  }

  public var kind: Kind
  public var severity: Severity
  public var occurrences: Int
  public var sampleLine: String
  public var remediation: Remediation

  public var id: String { kind.rawValue }

  public init(kind: Kind, severity: Severity, occurrences: Int, sampleLine: String, remediation: Remediation) {
    self.kind = kind
    self.severity = severity
    self.occurrences = occurrences
    self.sampleLine = sampleLine
    self.remediation = remediation
  }
}

/// Offline rule-based log analyzer for common Sunshine Enhanced for Mac failure modes.
public enum LogDiagnostics {
  private struct Rule: Sendable {
    let kind: LogFinding.Kind
    let severity: LogFinding.Severity
    let remediation: LogFinding.Remediation
    let matches: @Sendable (LogEntry) -> Bool
  }

  private static let rules: [Rule] = [
    Rule(
      kind: .encoderFailure,
      severity: .error,
      remediation: .openDisplay,
      matches: { entry in
        let lower = entry.message.lowercased()
        return entry.level >= .warning && (
          lower.contains("videotoolbox") && (lower.contains("fail") || lower.contains("error")) ||
          lower.contains("encoder probe failed") ||
          lower.contains("could not find video encoder")
        )
      }
    ),
    Rule(
      kind: .permissionDenied,
      severity: .error,
      remediation: .openPrivacy,
      matches: { entry in
        let lower = entry.message.lowercased()
        return entry.level >= .warning && (
          lower.contains("screen recording") && (lower.contains("denied") || lower.contains("permission")) ||
          lower.contains("accessibility") && (lower.contains("denied") || lower.contains("not trusted")) ||
          lower.contains("local network") && (lower.contains("denied") || lower.contains("permission") || lower.contains("hidden") || lower.contains("access")) ||
          lower.contains("hardware addresses are hidden") ||
          lower.contains("cgpreflightscreencaptureaccess")
        )
      }
    ),
    Rule(
      kind: .virtualDisplay,
      severity: .error,
      remediation: .openDesktop,
      matches: { entry in
        let lower = entry.message.lowercased()
        return entry.level >= .warning && (
          (lower.contains("virtual display") || lower.contains("cgvirtualdisplay")) &&
          (lower.contains("fail") || lower.contains("error") || lower.contains("unable"))
        )
      }
    ),
    Rule(
      kind: .portBind,
      severity: .error,
      remediation: .openNetwork,
      matches: { entry in
        let lower = entry.message.lowercased()
        return entry.level >= .warning && (
          lower.contains("address already in use") ||
          (lower.contains("bind") && lower.contains("failed"))
        )
      }
    ),
    Rule(
      kind: .audioCapture,
      severity: .warning,
      remediation: .openAudio,
      matches: { entry in
        let lower = entry.message.lowercased()
        return entry.level >= .warning && (
          (lower.contains("audio") || lower.contains("virtual microphone") || lower.contains("virtual speaker")) &&
          (lower.contains("fail") || lower.contains("unavailable") || lower.contains("not found"))
        )
      }
    ),
    Rule(
      kind: .networkLoss,
      severity: .warning,
      remediation: .openNetwork,
      matches: { entry in
        let lower = entry.message.lowercased()
        return entry.level >= .warning && (
          lower.contains("packet loss") ||
          lower.contains("congestion") ||
          lower.contains("rtsp") && lower.contains("timeout")
        )
      }
    ),
  ]

  public static func analyze(_ entries: [LogEntry]) -> [LogFinding] {
    var findings: [LogFinding] = []
    for rule in rules {
      var count = 0
      var lastLine = ""
      for entry in entries where rule.matches(entry) {
        count += 1
        lastLine = entry.rawLine
      }
      if count > 0 {
        findings.append(LogFinding(
          kind: rule.kind,
          severity: rule.severity,
          occurrences: count,
          sampleLine: lastLine,
          remediation: rule.remediation
        ))
      }
    }
    return findings
  }
}

/// Checks whether the bundled `SunshineEnhancedTouch.app` virtual touchscreen helper is ready:
/// requires macOS 27+, the helper bundle, and the `com.apple.developer.hid.virtual.device` entitlement.
public struct TouchHelperStatus: Equatable, Sendable {
  public enum State: Equatable, Sendable {
    /// macOS 27+, helper bundle present, and signed with the virtual HID device entitlement.
    case ready
    /// macOS 27+ and helper bundle present, but signed without the virtual HID entitlement.
    case missingEntitlement
    /// Running on macOS < 27, so gesture emulation is used regardless of the helper bundle.
    case unsupportedOS
    /// Helper bundle is not present inside the app bundle.
    case missingBundle
  }

  public var state: State
  public var present: Bool
  public var path: String

  public var isActive: Bool { state == .ready }

  public init(state: State = .missingBundle, present: Bool = false, path: String = "") {
    self.state = state
    self.present = present
    self.path = path
  }

  public static func current(
    bundle: Bundle = .main,
    osMajor: Int = ProcessInfo.processInfo.operatingSystemVersion.majorVersion,
    fileManager: FileManager = .default,
    hasEntitlement: ((URL) -> Bool)? = nil
  ) -> TouchHelperStatus {
    let url = bundle.bundleURL.appending(path: "Contents/Helpers/SunshineEnhancedTouch.app")
    let present = fileManager.fileExists(atPath: url.path)
    guard present else {
      return TouchHelperStatus(state: .missingBundle, present: false, path: url.path)
    }
    guard osMajor >= 27 else {
      return TouchHelperStatus(state: .unsupportedOS, present: true, path: url.path)
    }
    let entitled = hasEntitlement?(url) ?? hasVirtualHIDEntitlement(at: url)
    return TouchHelperStatus(
      state: entitled ? .ready : .missingEntitlement,
      present: true,
      path: url.path
    )
  }

  /// Inspects a bundle's code signature entitlements for `com.apple.developer.hid.virtual.device`.
  public static func hasVirtualHIDEntitlement(at bundleURL: URL) -> Bool {
    var staticCode: SecStaticCode?
    guard SecStaticCodeCreateWithPath(bundleURL as CFURL, [], &staticCode) == errSecSuccess,
          let code = staticCode else {
      return false
    }
    var info: CFDictionary?
    guard SecCodeCopySigningInformation(code, SecCSFlags(rawValue: kSecCSSigningInformation), &info) == errSecSuccess,
          let dict = info as? [String: Any],
          let entitlements = dict[kSecCodeInfoEntitlementsDict as String] as? [String: Any] else {
      return false
    }
    return (entitlements["com.apple.developer.hid.virtual.device"] as? Bool) == true
  }
}

/// Semantic version comparison for update checks (handles `v` prefixes, numeric segments, and pre-release tags).
public enum VersionComparison {
  /// Returns `true` only when `candidate` represents a strictly newer release than `current`.
  public static func isNewer(_ candidate: String, than current: String) -> Bool {
    let lhs = parse(candidate)
    let rhs = parse(current)
    guard !lhs.numbers.isEmpty, !rhs.numbers.isEmpty else { return false }
    let count = max(lhs.numbers.count, rhs.numbers.count)
    for idx in 0..<count {
      let a = idx < lhs.numbers.count ? lhs.numbers[idx] : 0
      let b = idx < rhs.numbers.count ? rhs.numbers[idx] : 0
      if a != b { return a > b }
    }
    // Same numeric core: a final release (no prerelease tag) is newer than a prerelease.
    switch (lhs.prerelease, rhs.prerelease) {
    case (nil, .some): return true
    case (.some, nil), (nil, nil): return false
    case (.some(let a), .some(let b)):
      return a.compare(b, options: .numeric) == .orderedDescending
    }
  }

  private struct ParsedVersion {
    let numbers: [Int]
    let prerelease: String?
  }

  private static func parse(_ raw: String) -> ParsedVersion {
    var trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
    if trimmed.hasPrefix("v") || trimmed.hasPrefix("V") {
      trimmed.removeFirst()
    }
    // Strip build metadata (`+...`)
    if let plus = trimmed.firstIndex(of: "+") {
      trimmed = String(trimmed[..<plus])
    }
    let parts = trimmed.split(separator: "-", maxSplits: 1, omittingEmptySubsequences: false)
    let core = String(parts.first ?? "")
    let pre = parts.count > 1 && !parts[1].isEmpty ? String(parts[1]) : nil
    let numbers = core.split(separator: ".").compactMap { Int($0) }
    return ParsedVersion(numbers: numbers, prerelease: pre)
  }
}

/// Explicit on-demand external IPv4 lookup for Network Overview diagnostics.
/// Never called automatically; runs only when the user clicks "Check External IP".
public enum PublicIPProbe {
  private struct IPResponse: Decodable {
    let ip: String
  }

  public static func fetchIPv4(timeout: TimeInterval = 4) async -> String? {
    guard let url = URL(string: "https://api.ipify.org?format=json") else { return nil }
    let config = URLSessionConfiguration.ephemeral
    config.timeoutIntervalForRequest = timeout
    config.timeoutIntervalForResource = timeout
    let session = URLSession(configuration: config)
    defer { session.invalidateAndCancel() }
    do {
      let (data, response) = try await session.data(from: url)
      guard let http = response as? HTTPURLResponse, (200..<300).contains(http.statusCode) else { return nil }
      let decoded = try JSONDecoder().decode(IPResponse.self, from: data)
      let trimmed = decoded.ip.trimmingCharacters(in: .whitespacesAndNewlines)
      return trimmed.isEmpty ? nil : trimmed
    } catch {
      return nil
    }
  }
}
