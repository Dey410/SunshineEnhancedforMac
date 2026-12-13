import Foundation
import HostKit
import Testing

@testable import AppUI

@Suite struct SessionHistoryTests {
  private let now = Date(timeIntervalSince1970: 1_800_000_000)

  private func session(_ index: Int, daysAgo: Double = 0, ended: Bool = true) -> SessionSummary {
    let start = now.addingTimeInterval(-daysAgo * 86_400 - Double(index))
    return SessionSummary(uuid: "s\(index)", clientName: "iPad", appName: "Desktop", startTime: start,
                          endTime: ended ? start.addingTimeInterval(60) : nil, durationSeconds: 60)
  }

  @Test func pagesFollowEachOtherWithoutRepeats() {
    var pages = HistoryPages(firstPage: (0..<HistoryPages.size).map { session($0) })
    #expect(pages.hasMore && pages.offset == HistoryPages.size)
    // One stream ended in between, so the next page starts with the last one shown.
    pages.append([session(HistoryPages.size - 1), session(HistoryPages.size)])
    #expect(pages.sessions.count == HistoryPages.size + 1)
    #expect(Set(pages.sessions.map(\.uuid)).count == pages.sessions.count)
    #expect(!pages.hasMore)
  }

  @Test func deletedRecordsMoveTheNextPageUp() {
    var pages = HistoryPages(firstPage: (0..<HistoryPages.size).map { session($0) })
    pages.remove(uuid: "s3")
    #expect(pages.offset == HistoryPages.size - 1 && !pages.sessions.contains { $0.uuid == "s3" })
    pages.remove(uuid: "unknown")
    #expect(pages.offset == HistoryPages.size - 1)
  }

  @Test func shorterRetentionDropsOlderRecords() {
    var pages = HistoryPages(firstPage: [session(0, daysAgo: 1), session(1, daysAgo: 29), session(2, daysAgo: 31)])
    pages.remove(olderThan: 30, now: now)
    #expect(pages.sessions.map(\.uuid) == ["s0", "s1"])
  }

  @Test func recordsAreGroupedByTheDayTheyStarted() throws {
    var calendar = Calendar(identifier: .gregorian)
    calendar.timeZone = try #require(TimeZone(identifier: "UTC"))
    let pages = HistoryPages(firstPage: [session(0), session(1), session(2, daysAgo: 1), session(3, ended: false)])
    let days = pages.days(calendar: calendar)
    #expect(days.map { $0.sessions.map(\.uuid) } == [["s0", "s1"], ["s2"]])
    let english = Locale(identifier: "en_US")
    #expect(Formatting.day(days[0].day, now: now, calendar: calendar, locale: english) == "Today")
    #expect(Formatting.day(days[1].day, now: now, calendar: calendar, locale: english) == "Yesterday")
    let older = now.addingTimeInterval(-400 * 86_400)
    #expect(Formatting.day(older, now: now, calendar: calendar, locale: english).contains("2025"))
  }

  @Test func pagesCoverADateOnceAnOlderStreamEnded() {
    let full = HistoryPages(firstPage: (0..<HistoryPages.size).map { session($0, daysAgo: Double($0)) })
    #expect(full.hasMore)
    #expect(full.covers(now.addingTimeInterval(-50 * 86_400)))
    // The oldest one read ended after this, so more may follow.
    #expect(!full.covers(now.addingTimeInterval(-200 * 86_400)))
    #expect(HistoryPages(firstPage: [session(0)]).covers(.distantPast))
  }

  private var utc: Calendar {
    var calendar = Calendar(identifier: .gregorian)
    calendar.timeZone = TimeZone(identifier: "UTC")!
    return calendar
  }

  @Test func overviewAddsUpDaysDevicesAndConnections() throws {
    func stream(_ uuid: String, _ client: String, _ path: String, daysAgo: Double, seconds: Double) -> SessionSummary {
      let start = now.addingTimeInterval(-daysAgo * 86_400)
      return SessionSummary(uuid: uuid, clientName: "old name", appName: "Desktop", startTime: start,
                            endTime: start.addingTimeInterval(seconds), durationSeconds: seconds,
                            clientUuid: client, connectionPath: path)
    }
    let clients = [PairedClient(uuid: "AA", name: "First"), PairedClient(uuid: "BB", name: "Second")]
    let overview = StreamOverview(sessions: [
      stream("1", "bb", "neighbor", daysAgo: 0, seconds: 600),
      stream("2", "AA", "router", daysAgo: 0, seconds: 300),
      stream("3", "BB", "beyond_network", daysAgo: 13, seconds: 1200),
      stream("4", "gone", "", daysAgo: 1, seconds: 60),
      stream("5", "AA", "usb", daysAgo: 14, seconds: 9000),
    ], clients: clients, now: now, calendar: utc)

    #expect(overview.days.count == StreamOverview.dayCount)
    #expect(overview.days.last?.date == utc.startOfDay(for: now))
    #expect(overview.count == 4 && overview.seconds == 2160)
    #expect(overview.longest?.uuid == "3")
    #expect(overview.days.last?.shares.map(\.name) == ["First", "Second"])
    // Devices keep their pairing order and current name; one that isn't paired comes last.
    #expect(overview.devices.map(\.slot) == [0, 1, nil])
    #expect(overview.devices.map(\.seconds) == [300, 1800, 60])
    // Both kinds of remote connection read the same, so they count together.
    #expect(overview.connections.map(\.seconds) == [1500, 600, 60])
    #expect(StreamOverview(sessions: [], clients: clients, now: now, calendar: utc).count == 0)
  }

  @Test func devicesKeepTheirColourWhenTheHistoryIsFiltered() {
    let clients = (0..<6).map { PairedClient(uuid: "c\($0)", name: "iPad \($0)") }
    func slot(_ uuid: String) -> Int? {
      DevicePalette.slot(of: SessionSummary(uuid: "s", clientName: "", appName: "", startTime: now, endTime: now,
                                            durationSeconds: 0, clientUuid: uuid), among: clients)
    }
    #expect(slot("C1") == 1 && slot("c3") == 3)
    #expect(slot("c4") == nil && slot("") == nil && slot("other") == nil)
  }

  @Test func timeAxisReachesTheLongestDayInFewSteps() {
    #expect(StreamOverview.axisValues(reaching: 7.9 * 3600) == [0, 2, 4, 6, 8].map { $0 * 3600 })
    #expect(StreamOverview.axisValues(reaching: 40 * 60) == [0, 10, 20, 30, 40].map { $0 * 60 })
    #expect(StreamOverview.axisValues(reaching: 30) == [0, 300])
    for hours in [0.2, 1, 3, 9, 17, 24, 40] {
      let values = StreamOverview.axisValues(reaching: hours * 3600)
      #expect(values.last! >= hours * 3600 && values.count <= 6)
    }
  }

  private func samples(_ count: Int, slow: Set<Int> = [], losses: Int = 0) -> [SessionSample] {
    (0..<count).map {
      SessionSample(timestamp: now.addingTimeInterval(Double($0) * 2), actualFps: 60, actualBitrateKbps: 8000,
                    encodeLatencyMs: slow.contains($0) ? 49.9 : 8, clientReportedLosses: losses)
    }
  }

  @Test func verdictsSayWhatCausedThem() throws {
    let slow = StreamVerdict(samples(2000, slow: [5, 900, 901, 1999]))
    #expect(slow.slow == 4 && slow.slowShare == "0.2%")
    let reason = try #require(slow.explanation(for: "degraded"))
    #expect(reason.contains("0.2%") && reason.contains("50 ms") && !reason.contains("lost"))
    #expect(StreamVerdict(samples(2000, slow: [1])).slowShare == "<0.1%")

    let both = try #require(StreamVerdict(samples(10, slow: [1], losses: 3)).explanation(for: "failed"))
    #expect(both.split(separator: "\n").count == 2)
    #expect(StreamVerdict(samples(10)).explanation(for: "healthy") != nil)
    // Over a longer stream, how often it happened says more than how many times.
    let long = try #require(StreamVerdict(samples(901, losses: 60)).explanation(for: "degraded"))
    #expect(long.contains("60") && long.contains("2.0"))
    // Samples that don't show a problem can't explain one.
    #expect(StreamVerdict(samples(10)).explanation(for: "degraded") == nil)
    #expect(StreamVerdict([]).explanation(for: "degraded") == nil)
  }

  @Test func longStreamsKeepTheirPeaksWithFewerPoints() {
    let points = StreamPoint.points(from: samples(6847, slow: [3333]))
    #expect(points.count <= 240)
    #expect(points.filter { $0.latencyMs > StreamVerdict.slowMs }.count == 1)
    #expect(points.allSatisfy { abs($0.fps - 60) < 0.001 && abs($0.mbps - 8) < 0.001 })
    #expect(StreamPoint.points(from: samples(3)).count == 3)
  }

  @Test func streamAxisNamesWholeMinutes() {
    let start = utc.startOfDay(for: now).addingTimeInterval(13 * 3600 + 57 * 60 + 20)
    let hour = StreamPoint.axisTimes(in: start...start.addingTimeInterval(4336), calendar: utc)
    #expect(hour.map { Int($0.timeIntervalSince(start)) } == [160, 1060, 1960, 2860, 3760])
    // Too short to reach a whole minute: its start, once.
    #expect(StreamPoint.axisTimes(in: start...start.addingTimeInterval(5), calendar: utc) == [start])
  }

  @Test func rowsSayWhenAndWhatWasStreamed() {
    let english = Locale(identifier: "en_US")
    let start = utc.startOfDay(for: now).addingTimeInterval(23 * 3600 + 20 * 60)
    func range(_ seconds: Double) -> String {
      Formatting.timeRange(start, start.addingTimeInterval(seconds), calendar: utc, locale: english)
        .replacingOccurrences(of: "\u{202F}", with: " ").replacingOccurrences(of: "\u{2009}", with: " ")
    }
    #expect(range(5) == "11:20 PM")
    #expect(range(360) == "11:20 – 11:26 PM")
    #expect(range(3600) == "11:20 PM – 12:20 AM")

    #expect(Formatting.shown(app: "桌面 · 替换主屏", layout: "exclusive") == Formatting.layout("exclusive"))
    #expect(Formatting.shown(app: "Desktop", layout: "") == "Desktop")
    #expect(Formatting.shown(app: "Steam", layout: "extended") == "Steam")
    #expect(Formatting.shown(app: "", layout: "") == nil)
  }

  @Test func shortcutNamesAreQuoted() {
    #expect(ShortcutCommand.command(for: "Lights Off") == #"/usr/bin/shortcuts run "Lights Off""#)
    #expect(ShortcutCommand.command(for: "It's Late") == #"/usr/bin/shortcuts run "It\'s Late""#)
    #expect(ShortcutCommand.command(for: #"Say "hi" \ bye"#) == #"/usr/bin/shortcuts run "Say \"hi\" \\ bye""#)
    #expect(ShortcutCommand.parse("b\na 10\na 2\n") == ["a 2", "a 10", "b"])
  }
}
