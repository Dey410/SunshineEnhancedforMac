import AppKit
import Foundation
import HostKit
import Testing

@testable import AppUI

private func stream(_ name: String) -> ActiveSession {
  ActiveSession(uuid: UUID().uuidString, clientName: name, appName: "Desktop", width: 0, height: 0, targetFps: 0,
                codec: "", uptimeSeconds: 0, actualFps: 0, actualBitrateKbps: 0)
}

@Suite struct StatusSummaryTests {
  @Test func everyPhaseHasItsWords() {
    let cases: [(ServicePhase, StatusSummary.Tone, String, String)] = [
      (.running, .running, "Service running", "Running"),
      (.starting, .busy, "Starting service…", "Starting…"),
      (.stopping, .busy, "Stopping service…", "Stopping…"),
      (.stopped, .stopped, "Service stopped", "Stopped"),
      (.failed(.exited(code: 1)), .problem, "Service keeps quitting", "Quit unexpectedly"),
      (.missing, .problem, "Service can't start", "Can't start"),
      (.unreachable, .problem, "Can't reach the service", "Not connected"),
    ]
    for (phase, tone, title, short) in cases {
      let summary = StatusSummary(phase: phase, streams: [])
      #expect(summary.tone == tone)
      #expect(summary.title == title)
      #expect(summary.short == short)
      #expect(!summary.detail.isEmpty)
    }
  }

  @Test func streamingNamesTheDevice() {
    let one = StatusSummary(phase: .running, streams: [stream("iPad Pro")])
    #expect(one.tone == .streaming)
    #expect(one.title == "Streaming to iPad Pro")
    #expect(one.short == one.title)
    #expect(StatusSummary(phase: .running, streams: [stream("")]).title == "Streaming to 1 devices")
    #expect(StatusSummary(phase: .running, streams: [stream("iPad"), stream("Mac")]).title == "Streaming to 2 devices")
    // Streams of a stopping service don't count.
    #expect(StatusSummary(phase: .stopping, streams: [stream("iPad")]).tone == .busy)
  }

  @Test func failureSaysHowItEnded() {
    #expect(StatusSummary.describe(.exited(code: 3)) == "exit code 3")
    #expect(StatusSummary.describe(.signaled(SIGSEGV)) == "signal 11")
    #expect(StatusSummary.describe(.restartRequested) == "restart")
    #expect(StatusSummary(phase: .failed(.signaled(SIGABRT)), streams: []).detail.contains("signal 6"))
  }

  @Test func menuBarSymbolsExist() {
    let cases: [(StatusSummary.Tone, StatusSummary)] = [
      (.running, StatusSummary(phase: .running, streams: [])),
      (.streaming, StatusSummary(phase: .running, streams: [stream("iPad")])),
      (.paused, StatusSummary(phase: .running, streams: [], sessionStatus: SessionStatus(appRunning: true, appName: "Desktop", paused: true))),
      (.busy, StatusSummary(phase: .starting, streams: [])),
      (.stopped, StatusSummary(phase: .stopped, streams: [])),
      (.problem, StatusSummary(phase: .missing, streams: [])),
    ]
    var symbols = Set<String>()
    for (tone, summary) in cases {
      #expect(summary.tone == tone)
      #expect(NSImage(systemSymbolName: summary.menuBarSymbol, accessibilityDescription: nil) != nil)
      symbols.insert(summary.menuBarSymbol)
    }
    #expect(symbols.count == cases.count)
  }

  @Test func phasesFollowTheSupervisor() {
    let endpoint = APIEndpoint.loopback(port: 1, token: "t", certSHA256: "")
    #expect(ServicePhase(.running(endpoint)) == .running)
    #expect(ServicePhase(.starting) == .starting)
    #expect(ServicePhase(.stopping) == .stopping)
    #expect(ServicePhase(.stopped) == .stopped)
    #expect(ServicePhase(.failed(.signaled(9))) == .failed(.signaled(9)))
    #expect(ServicePhase(.unavailable(.alreadyRunning)) == .missing)
    #expect(ServicePhase.running.isOn && ServicePhase.starting.isOn && !ServicePhase.stopped.isOn)
    #expect(ServicePhase.starting.isBusy && ServicePhase.stopping.isBusy && !ServicePhase.running.isBusy)
  }
}

@Suite struct FormattingTests {
  private var calendar: Calendar {
    var calendar = Calendar(identifier: .gregorian)
    calendar.timeZone = TimeZone(identifier: "Asia/Shanghai")!
    return calendar
  }

  private func date(_ year: Int, _ month: Int, _ day: Int, _ hour: Int, _ minute: Int) -> Date {
    calendar.date(from: DateComponents(year: year, month: month, day: day, hour: hour, minute: minute))!
  }

  @Test(arguments: [
    (0.0, "Less than a minute"), (59, "Less than a minute"), (-5, "Less than a minute"),
    (60, "1 min"), (2520, "42 min"), (3600, "1 hr"), (7440, "2 hr 4 min"), (7199, "1 hr 59 min"),
  ])
  func durations(seconds: Double, text: String) {
    #expect(Formatting.duration(seconds) == text)
  }

  @Test func recentTimesSayTodayOrYesterday() {
    let now = date(2026, 12, 4, 20, 0)
    let english = Locale(identifier: "en_US_POSIX")
    #expect(Formatting.when(date(2026, 12, 4, 10, 42), now: now, calendar: calendar, locale: Locale(identifier: "zh-Hans"))
      == "Today 10:42")
    #expect(Formatting.when(date(2026, 12, 3, 21, 30), now: now, calendar: calendar, locale: Locale(identifier: "zh-Hans"))
      == "Yesterday 21:30")
    #expect(Formatting.when(date(2026, 12, 3, 21, 30), now: now, calendar: calendar, locale: english)
      .hasPrefix("Yesterday 9:30"))
  }

  @Test func olderTimesGiveTheDate() {
    let now = date(2026, 12, 4, 20, 0)
    let chinese = Locale(identifier: "zh-Hans")
    #expect(Formatting.when(date(2026, 12, 2, 14, 5), now: now, calendar: calendar, locale: chinese) == "12月2日 14:05")
    #expect(Formatting.when(date(2025, 11, 28, 8, 15), now: now, calendar: calendar, locale: chinese) == "2025年11月28日")
    #expect(Formatting.when(date(2025, 11, 28, 8, 15), now: now, calendar: calendar,
                            locale: Locale(identifier: "en_US")) == "Nov 28, 2025")
  }

  @Test func pictureLeavesOutWhatIsUnknown() {
    #expect(Formatting.picture(width: 2752, height: 2064, fps: 120, codec: "HEVC") == "2752 × 2064, 120 Hz, HEVC")
    #expect(Formatting.picture(width: 0, height: 2064, fps: 60, codec: "") == "60 Hz")
    #expect(Formatting.picture(width: 0, height: 0, fps: 0, codec: "") == "")
  }

  @Test func rateIsInFramesAndMegabits() {
    #expect(Formatting.rate(fps: 119.6, kbps: 48211) == "120 fps, 48.2 Mbps")
    #expect(Formatting.rate(fps: 0, kbps: 0) == "0 fps, 0.0 Mbps")
  }

  @Test func connectionPathsAndLayoutsFormatCleanly() {
    #expect(Formatting.connectionPath("usb") == "USB Wired")
    #expect(Formatting.connectionPath("neighbor") == "Home Wi-Fi")
    #expect(Formatting.connectionPath("this_mac") == "Home Wi-Fi")
    #expect(Formatting.connectionPath("router") == "Remote")
    #expect(Formatting.connectionPath("beyond_network") == "Remote")
    #expect(Formatting.connectionPath("") == nil)

    #expect(Formatting.connectionSymbol("usb") == "cable.connector")
    #expect(Formatting.connectionSymbol("neighbor") == "wifi")
    #expect(Formatting.connectionSymbol("router") == "globe")

    #expect(Formatting.layout("extended") == "Extend")
    #expect(Formatting.layout("exclusive") == "Replace Main")
    #expect(Formatting.layout("physical") == "Physical Display")
    #expect(Formatting.layout("") == nil)

    #expect(Formatting.deviceSymbol(for: "iPad Pro 11\"") == "ipad.landscape")
    #expect(Formatting.deviceSymbol(for: "iPad mini") == "ipad.landscape")
    #expect(Formatting.deviceSymbol(for: "iPhone 16 Pro") == "iphone")
    #expect(Formatting.deviceSymbol(for: "MacBook Pro") == "laptopcomputer")
    #expect(Formatting.deviceSymbol(for: "Mac") == "desktopcomputer")
    #expect(Formatting.deviceSymbol(for: "Apple TV 4K") == "appletv")
    #expect(Formatting.deviceSymbol(for: "Steam Deck") == "gamecontroller")
    #expect(Formatting.deviceSymbol(for: "") == "ipad.landscape")
  }
}

@Suite(.serialized) struct AppLanguageTests {
  @Test(arguments: [
    ("zh", ["zh-Hans", "en"]), ("zh_CN", ["zh-Hans", "en"]), ("zh-Hans", ["zh-Hans", "en"]),
    ("en", ["en"]), ("en_US", ["en"]), ("en_GB", ["en"]),
    ("de", nil), ("zh_TW", nil), (nil, nil),
  ] as [(String?, [String]?)])
  func serviceLocaleChoosesTheLanguage(locale: String?, languages: [String]?) {
    #expect(AppLanguage.languages(forServiceLocale: locale) == languages)
  }

  @Test func configIsReadLikeTheServiceReadsIt() {
    let text = """
      # locale = en
      port = 47989
        locale   =   zh   # chosen in Settings
      empty =
      locale_extra = fr
      """
    #expect(AppLanguage.configValue("locale", in: text) == "zh")
    #expect(AppLanguage.configValue("port", in: text) == "47989")
    #expect(AppLanguage.configValue("empty", in: text) == nil)
    #expect(AppLanguage.configValue("missing", in: text) == nil)
    #expect(AppLanguage.configValue("locale", in: "locale = en\nlocale = zh") == "zh")
  }

  @Test func configFileIsUnderHome() {
    #expect(AppLanguage.serviceConfigFile(environment: ["HOME": "/Users/me"]).path ==
      "/Users/me/.config/sunshine-enhanced/sunshine.conf")
    #expect(AppLanguage.serviceConfigFile(environment: [:]).path.hasSuffix("/.config/sunshine-enhanced/sunshine.conf"))
  }

  @Test func serviceLocaleGoesIntoTheArgumentsDomain() throws {
    let home = FileManager.default.temporaryDirectory.appending(path: "language-\(UUID().uuidString)")
    let folder = home.appending(path: ".config/sunshine-enhanced")
    try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    let defaults = try #require(UserDefaults(suiteName: "language-test-\(UUID().uuidString)"))
    let original = defaults.volatileDomain(forName: UserDefaults.argumentDomain)
    defer { defaults.setVolatileDomain(original, forName: UserDefaults.argumentDomain) }
    var cleared = original
    cleared.removeValue(forKey: "AppleLanguages")
    defaults.setVolatileDomain(cleared, forName: UserDefaults.argumentDomain)

    // No config file, or a locale the app doesn't have: macOS decides.
    AppLanguage.applyServiceLocale(environment: ["HOME": home.path], defaults: defaults)
    #expect(defaults.volatileDomain(forName: UserDefaults.argumentDomain)["AppleLanguages"] == nil)
    try "locale = ja\n".write(to: folder.appending(path: "sunshine.conf"), atomically: true, encoding: .utf8)
    AppLanguage.applyServiceLocale(environment: ["HOME": home.path], defaults: defaults)
    #expect(defaults.volatileDomain(forName: UserDefaults.argumentDomain)["AppleLanguages"] == nil)

    try "locale = zh\n".write(to: folder.appending(path: "sunshine.conf"), atomically: true, encoding: .utf8)
    AppLanguage.applyServiceLocale(environment: ["HOME": home.path], defaults: defaults)
    #expect(defaults.volatileDomain(forName: UserDefaults.argumentDomain)["AppleLanguages"] as? [String] ==
      ["zh-Hans", "en"])

    // A language given on the command line wins.
    var chosen = cleared
    chosen["AppleLanguages"] = ["en"]
    defaults.setVolatileDomain(chosen, forName: UserDefaults.argumentDomain)
    AppLanguage.applyServiceLocale(environment: ["HOME": home.path], defaults: defaults)
    #expect(defaults.volatileDomain(forName: UserDefaults.argumentDomain)["AppleLanguages"] as? [String] == ["en"])
  }

  @Test func datesUseTheAppsLanguage() {
    #expect(!AppLanguage.locale.identifier.isEmpty)
  }
}

@Suite struct MacModelTests {
  @Test(arguments: [
    ("Mac mini (2024)", "macmini"), ("MacBook Pro (14-inch, 2024)", "laptopcomputer"), ("MacBook Air", "laptopcomputer"),
    ("Mac Studio (2025)", "macstudio"), ("Mac Pro (2023)", "macpro.gen3"), ("iMac (24-inch, 2024)", "desktopcomputer"),
  ])
  func productNamesPickASymbol(name: String, symbol: String) {
    #expect(MacModel.symbol(forProductName: name) == symbol)
    #expect(NSImage(systemSymbolName: symbol, accessibilityDescription: nil) != nil)
  }

  @Test func thisMacHasANameAndASymbol() {
    #expect(MacModel.symbol(forProductName: nil) == "desktopcomputer")
    let symbol = MacModel.symbol(forProductName: MacModel.productName())
    #expect(NSImage(systemSymbolName: symbol, accessibilityDescription: nil) != nil)
    #expect(!MacModel.computerName().isEmpty)
  }
}
