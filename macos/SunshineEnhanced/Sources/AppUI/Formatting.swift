import Foundation

/// How the app writes times, durations and stream details.
public enum Formatting {
  /// A stream's length, such as 「42 分钟」 or 「2 小时 4 分钟」.
  public static func duration(_ seconds: Double) -> String {
    let minutes = Int((max(seconds, 0) / 60).rounded(.down))
    if minutes < 1 {
      return String(localized: "Less than a minute")
    }
    let hours = minutes / 60
    let rest = minutes % 60
    if hours == 0 {
      return String(localized: "\(minutes) min")
    }
    if rest == 0 {
      return String(localized: "\(hours) hr")
    }
    return String(localized: "\(hours) hr \(rest) min")
  }

  /// When something happened, such as 「今天 10:42」, 「昨天 21:30」 or 「12月2日 14:05」.
  /// - Parameters:
  ///   - date: The moment.
  ///   - now: The current time.
  ///   - calendar: The calendar that decides what today is.
  ///   - locale: The language to write it in.
  public static func when(_ date: Date, now: Date = Date(), calendar: Calendar = .current,
                          locale: Locale = AppLanguage.locale) -> String {
    let time = format(date, template: "jmm", calendar: calendar, locale: locale)
    if calendar.isDate(date, inSameDayAs: now) {
      return String(localized: "Today \(time)")
    }
    if let yesterday = calendar.date(byAdding: .day, value: -1, to: now), calendar.isDate(date, inSameDayAs: yesterday) {
      return String(localized: "Yesterday \(time)")
    }
    if calendar.isDate(date, equalTo: now, toGranularity: .year) {
      return format(date, template: "MMMdjmm", calendar: calendar, locale: locale)
    }
    return format(date, template: "yMMMd", calendar: calendar, locale: locale)
  }

  /// A stream's picture, such as 「2752 × 2064，120 Hz，HEVC」.
  public static func picture(width: Int, height: Int, fps: Int, codec: String) -> String {
    var parts: [String] = []
    if width > 0, height > 0 {
      parts.append("\(width) × \(height)")
    }
    if fps > 0 {
      parts.append("\(fps) Hz")
    }
    if !codec.isEmpty {
      parts.append(codec)
    }
    return parts.joined(separator: String(localized: ", "))
  }

  /// What a stream sends now, such as 「120 fps，48.2 Mbps」.
  public static func rate(fps: Double, kbps: Double) -> String {
    let frames = String(Int(fps.rounded()))
    let megabits = String(format: "%.1f", kbps / 1000)
    return String(localized: "\(frames) fps, \(megabits) Mbps")
  }

  /// Localized label for a session's network connection path, or nil when unknown.
  public static func connectionPath(_ raw: String) -> String? {
    switch raw.lowercased() {
    case "usb":
      String(localized: "USB Wired")
    case "neighbor", "this_mac":
      String(localized: "Home Wi-Fi")
    case "router", "beyond_network":
      String(localized: "Remote")
    default:
      nil
    }
  }

  /// SF Symbol representing a session's network connection path.
  public static func connectionSymbol(_ raw: String) -> String {
    switch raw.lowercased() {
    case "usb":
      "cable.connector"
    case "neighbor", "this_mac":
      "wifi"
    case "router", "beyond_network":
      "globe"
    default:
      "network"
    }
  }

  /// SF Symbol matching a paired device or client name (defaults to `ipad.landscape`).
  public static func deviceSymbol(for name: String) -> String {
    let lower = name.lowercased()
    if lower.contains("ipad") {
      return "ipad.landscape"
    }
    if lower.contains("iphone") || lower.contains("pixel") || lower.contains("galaxy") || lower.contains("android") || lower.contains("phone") {
      return "iphone"
    }
    if lower.contains("macbook") || lower.contains("laptop") {
      return "laptopcomputer"
    }
    if lower.contains("mac") || lower.contains("imac") || lower.contains("studio") || lower.contains("mini") {
      return "desktopcomputer"
    }
    if lower.contains("apple tv") || lower.contains("shield") || lower.hasSuffix(" tv") || lower == "tv" {
      return "appletv"
    }
    if lower.contains("vision") {
      return "visionpro"
    }
    if lower.contains("deck") || lower.contains("ally") || lower.contains("legion") || lower.contains("gamepad") {
      return "gamecontroller"
    }
    return "ipad.landscape"
  }

  /// Localized label for a resolved display layout (`extended`, `exclusive`, `physical`), or nil.
  public static func layout(_ raw: String) -> String? {
    switch raw.lowercased() {
    case "extended":
      String(localized: "Extend")
    case "exclusive":
      String(localized: "Replace Main")
    case "physical":
      String(localized: "Physical Display")
    default:
      nil
    }
  }

  /// The time of day, such as `9:41 AM`.
  public static func time(_ date: Date, calendar: Calendar = .current, locale: Locale = AppLanguage.locale) -> String {
    format(date, template: "jmm", calendar: calendar, locale: locale)
  }

  /// A day as a heading: today, yesterday, or its date.
  public static func day(_ date: Date, now: Date = Date(), calendar: Calendar = .current,
                         locale: Locale = AppLanguage.locale) -> String {
    if calendar.isDate(date, inSameDayAs: now) {
      return String(localized: "Today")
    }
    if let yesterday = calendar.date(byAdding: .day, value: -1, to: now), calendar.isDate(date, inSameDayAs: yesterday) {
      return String(localized: "Yesterday")
    }
    let sameYear = calendar.isDate(date, equalTo: now, toGranularity: .year)
    return format(date, template: sameYear ? "MMMdEEE" : "yMMMd", calendar: calendar, locale: locale)
  }

  /// A day in as few characters as a chart's axis needs, such as `12/10`.
  public static func shortDay(_ date: Date, calendar: Calendar = .current, locale: Locale = AppLanguage.locale) -> String {
    format(date, template: "Md", calendar: calendar, locale: locale)
  }

  /// When a stream started and ended, such as `11:20 – 11:26 PM`.
  public static func timeRange(_ start: Date, _ end: Date, calendar: Calendar = .current,
                               locale: Locale = AppLanguage.locale) -> String {
    let times = [start, end].map { time($0, calendar: calendar, locale: locale) }
    guard times[0] != times[1] else { return times[0] }
    // Across midnight the interval formatter adds both dates, which the list already groups by.
    guard calendar.isDate(start, inSameDayAs: end) else { return times.joined(separator: " – ") }
    let formatter = DateIntervalFormatter()
    formatter.locale = locale
    formatter.calendar = calendar
    formatter.timeZone = calendar.timeZone
    formatter.dateTemplate = "jmm"
    return formatter.string(from: start, to: end)
  }

  /// A UI scale setting.
  static func scale(_ percent: Int) -> String {
    percent < 0 ? String(localized: "Auto") : "\(max(percent, 100))%"
  }

  /// A resolution and refresh rate, such as 2560 × 1440 · 60 Hz.
  static func mode(width: Int, height: Int, refresh: Double) -> String {
    let rate = refresh.formatted(.number.precision(.fractionLength(0...2)).grouping(.never))
    return "\(width) × \(height) · \(rate) Hz"
  }

  /// The video formats the service may use (`hevc_mode`).
  static func encoding(hevcMode: Int) -> String {
    switch hevcMode {
    case 1: "H.264"
    case 2: "HEVC SDR"
    case 3: "HEVC Main10 HDR"
    default: String(localized: "Auto (incl. HDR)")
    }
  }

  /// What a desktop layout does to the displays.
  static func layoutDetail(_ raw: String?) -> String? {
    switch raw {
    case "automatic": String(localized: "Uses Extend over USB or Home Wi-Fi, and Replace Main when connecting remotely.")
    case "extended": String(localized: "Adds the iPad beside your Mac display so you can drag windows across.")
    case "exclusive": String(localized: "Turns off physical displays and moves the menu bar and Dock onto the iPad.")
    default: nil
    }
  }

  /// What a stream showed: how a desktop was laid out, or the app's name.
  public static func shown(app: String, layout raw: String) -> String? {
    let isDesktop = app.isEmpty || app.hasPrefix("Desktop") || app.hasPrefix("桌面")
    if isDesktop, let layout = layout(raw) { return layout }
    return app.isEmpty ? nil : app
  }

  private static func format(_ date: Date, template: String, calendar: Calendar, locale: Locale) -> String {
    let formatter = DateFormatter()
    formatter.locale = locale
    formatter.calendar = calendar
    formatter.timeZone = calendar.timeZone
    formatter.setLocalizedDateFormatFromTemplate(template)
    return formatter.string(from: date)
  }
}
