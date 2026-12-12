import AppKit
import Charts
import HostKit
import SwiftUI

/// The colours that tell devices apart in the stream history. A device keeps its colour however
/// the history is filtered. Orange and red stay free for streams with problems.
enum DevicePalette {
  /// Light and dark steps, in pairing order.
  private static let steps: [(light: UInt32, dark: UInt32)] = [
    (0x257DE0, 0x338CED), (0x00B894, 0x00A888), (0x6A4CE2, 0x9887EF), (0xEE7FAC, 0xE24D8B),
  ]

  /// The colour for a device, or grey for one that isn't paired any more or doesn't fit.
  static func color(_ slot: Int?) -> Color {
    guard let slot, steps.indices.contains(slot) else { return Color(nsColor: .systemGray) }
    let step = steps[slot]
    return Color(nsColor: NSColor(name: nil) { appearance in
      let hex = appearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua ? step.dark : step.light
      return NSColor(srgbRed: CGFloat(hex >> 16 & 0xFF) / 255, green: CGFloat(hex >> 8 & 0xFF) / 255,
                     blue: CGFloat(hex & 0xFF) / 255, alpha: 1)
    })
  }

  /// The place a stream's device has among the paired ones, or nil for any other device.
  static func slot(of session: SessionSummary, among clients: [PairedClient]) -> Int? {
    guard !session.clientUuid.isEmpty,
          let index = clients.firstIndex(where: { $0.uuid.caseInsensitiveCompare(session.clientUuid) == .orderedSame }),
          steps.indices.contains(index) else { return nil }
    return index
  }
}

/// How much was streamed in the last two weeks, by day, device and connection.
struct StreamOverview {
  static let dayCount = 14

  /// The time one device or connection took.
  struct Share: Identifiable, Equatable {
    /// The device's place among the paired ones, or nil when it has none.
    var slot: Int?
    var name: String
    var symbol = ""
    var seconds: Double
    var id: String { "\(slot ?? -1) \(name)" }
  }

  struct Day: Identifiable, Equatable {
    var date: Date
    var count = 0
    /// The devices that streamed, in pairing order.
    var shares: [Share] = []
    var seconds: Double { shares.reduce(0) { $0 + $1.seconds } }
    var id: Date { date }
    /// The day's place on the chart, which gives every day a slot of its own.
    var slot: String { String(Int(date.timeIntervalSince1970)) }
  }

  let days: [Day]
  let devices: [Share]
  let connections: [Share]
  let longest: SessionSummary?

  var seconds: Double { days.reduce(0) { $0 + $1.seconds } }
  var count: Int { days.reduce(0) { $0 + $1.count } }

  /// The first day the overview shows.
  static func start(now: Date = Date(), calendar: Calendar = .current) -> Date {
    let today = calendar.startOfDay(for: now)
    return calendar.date(byAdding: .day, value: 1 - dayCount, to: today) ?? today
  }

  /// A stream counts on the day it started, like in the list beside the overview.
  init(sessions: [SessionSummary], clients: [PairedClient], now: Date = Date(), calendar: Calendar = .current) {
    let start = Self.start(now: now, calendar: calendar)
    let shown = sessions.filter { $0.startTime >= start && $0.startTime <= now }
    let byDay = Dictionary(grouping: shown) { calendar.startOfDay(for: $0.startTime) }
    days = (0..<Self.dayCount).compactMap { calendar.date(byAdding: .day, value: $0, to: start) }.map { date in
      let sessions = byDay[date] ?? []
      return Day(date: date, count: sessions.count, shares: Self.devices(in: sessions, clients: clients))
    }
    devices = Self.devices(in: shown, clients: clients)
    connections = Dictionary(grouping: shown) { Formatting.connectionPath($0.connectionPath) }
      .map { name, sessions in
        Share(name: name ?? String(localized: "Unknown"),
              symbol: Formatting.connectionSymbol(sessions[0].connectionPath), seconds: Self.total(sessions))
      }
      .sorted { ($0.seconds, $1.name) > ($1.seconds, $0.name) }
    longest = shown.max { $0.durationSeconds < $1.durationSeconds }
  }

  private static func total(_ sessions: [SessionSummary]) -> Double {
    sessions.reduce(0) { $0 + max($1.durationSeconds, 0) }
  }

  private static func devices(in sessions: [SessionSummary], clients: [PairedClient]) -> [Share] {
    Dictionary(grouping: sessions) { DevicePalette.slot(of: $0, among: clients) }
      .map { slot, sessions in
        Share(slot: slot, name: slot.map { clients[$0].name } ?? String(localized: "Other Devices"),
              seconds: total(sessions))
      }
      .sorted { ($0.slot ?? .max) < ($1.slot ?? .max) }
  }

  /// Round steps for the time axis: at most four of them reach the longest day.
  static func axisValues(reaching longest: Double) -> [Double] {
    let minutes: [Double] = [5, 10, 15, 30, 60, 120, 180, 240, 360]
    let step = (minutes.first { $0 * 60 * 4 >= longest } ?? 480) * 60
    return (0...max(1, Int((longest / step).rounded(.up)))).map { Double($0) * step }
  }
}

/// What the stream history shows until a stream is chosen.
struct StreamOverviewPane: View {
  let overview: StreamOverview
  /// The device the history is narrowed to, or nil for all of them.
  let device: String?
  let onSelectDay: (Date) -> Void
  let onSelectStream: (SessionSummary) -> Void

  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 14) {
        VStack(alignment: .leading, spacing: 2) {
          Text("Last \(StreamOverview.dayCount) Days")
            .font(.title2.weight(.semibold))
          Group {
            if let device { Text(verbatim: device) } else { Text("All Devices") }
          }
          .font(.callout)
          .foregroundStyle(.secondary)
        }
        .padding(.bottom, 2)

        if overview.count == 0 {
          SurfaceCard {
            Text("No streams in this time. Older ones are in the list.")
              .font(.callout)
              .foregroundStyle(.secondary)
              .frame(maxWidth: .infinity, alignment: .center)
              .padding(.vertical, 28)
          }
        } else {
          figures
          SurfaceCard(padding: 16) {
            VStack(alignment: .leading, spacing: 12) {
              HStack(spacing: 12) {
                Text("Time per Day").font(.callout.weight(.semibold))
                Spacer(minLength: 8)
                if overview.devices.count > 1 {
                  ForEach(overview.devices) { share in
                    HStack(spacing: 5) {
                      RoundedRectangle(cornerRadius: 2).fill(DevicePalette.color(share.slot)).frame(width: 9, height: 9)
                      Text(verbatim: share.name).lineLimit(1)
                    }
                    .font(.caption)
                    .foregroundStyle(.secondary)
                  }
                }
              }
              StreamDaysChart(days: overview.days, onSelect: onSelectDay)
            }
          }
          HStack(alignment: .top, spacing: 14) {
            if device == nil {
              shares(title: "By Device", overview.devices) { share in
                RoundedRectangle(cornerRadius: 2).fill(DevicePalette.color(share.slot)).frame(width: 9, height: 9)
              } tint: { DevicePalette.color($0.slot) }
            }
            shares(title: "By Connection", overview.connections) { share in
              Image(systemName: share.symbol).font(.caption).foregroundStyle(.secondary)
            } tint: { _ in Color.secondary }
          }
          .fixedSize(horizontal: false, vertical: true)
        }
      }
      .frame(maxWidth: 860)
      .padding(20)
      .frame(maxWidth: .infinity)
    }
  }

  private var figures: some View {
    SurfaceCard(padding: 0) {
      HStack(spacing: 0) {
        figure(title: "Time Streamed", Formatting.duration(overview.seconds))
        Divider()
        figure(title: "Streams", overview.count.formatted())
        if let longest = overview.longest {
          Divider()
          Button { onSelectStream(longest) } label: {
            figure(title: "Longest Stream", Formatting.duration(longest.durationSeconds), opens: true)
          }
          .buttonStyle(HoverHighlightButtonStyle())
          .help(Formatting.when(longest.startTime))
        }
      }
      .fixedSize(horizontal: false, vertical: true)
    }
    .clipShape(.rect(cornerRadius: 14))
  }

  private func figure(title: LocalizedStringKey, _ value: String, opens: Bool = false) -> some View {
    HStack(spacing: 6) {
      VStack(alignment: .leading, spacing: 3) {
        Text(title).font(.caption).foregroundStyle(.secondary)
        Text(verbatim: value)
          .font(.title3.weight(.semibold))
          .lineLimit(1)
          .minimumScaleFactor(0.8)
      }
      Spacer(minLength: 0)
      if opens {
        Image(systemName: "chevron.right").font(.caption2.weight(.semibold)).foregroundStyle(.tertiary)
      }
    }
    .padding(.horizontal, 16)
    .padding(.vertical, 12)
    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .leading)
  }

  private func shares(title: LocalizedStringKey, _ shares: [StreamOverview.Share],
                      @ViewBuilder mark: @escaping (StreamOverview.Share) -> some View,
                      tint: @escaping (StreamOverview.Share) -> Color) -> some View {
    SurfaceCard(padding: 16, fillHeight: true) {
      VStack(alignment: .leading, spacing: 12) {
        Text(title).font(.callout.weight(.semibold))
        ForEach(shares) { share in
          VStack(alignment: .leading, spacing: 5) {
            HStack(spacing: 6) {
              mark(share).frame(width: 14)
              Text(verbatim: share.name).lineLimit(1)
              Spacer(minLength: 8)
              Text(verbatim: Formatting.duration(share.seconds))
                .foregroundStyle(.secondary)
                .monospacedDigit()
                .fixedSize()
            }
            .font(.callout)
            GeometryReader { geo in
              Capsule().fill(.quaternary)
              Capsule().fill(tint(share))
                .frame(width: max(4, geo.size.width * share.seconds / max(overview.seconds, 1)))
            }
            .frame(height: 4)
            .accessibilityHidden(true)
          }
          .accessibilityElement(children: .combine)
        }
      }
    }
  }
}

/// A bar per day, stacked by device. Hovering names the day's figures; a click shows the day in
/// the list.
private struct StreamDaysChart: View {
  let days: [StreamOverview.Day]
  let onSelect: (Date) -> Void
  @State private var hovered: Date?
  private static let plotHeight: CGFloat = 150

  private struct Segment: Identifiable {
    let day: StreamOverview.Day
    let share: StreamOverview.Share
    let start: Double
    let end: Double
    let isTop: Bool
    var id: String { "\(day.date.timeIntervalSince1970) \(share.id)" }
  }

  private var axis: [Double] { StreamOverview.axisValues(reaching: days.map(\.seconds).max() ?? 0) }

  /// The stacked pieces, with two points of background between them.
  private func segments(reaching top: Double) -> [Segment] {
    let gap = top * 2 / Self.plotHeight
    return days.flatMap { day in
      var base = 0.0
      return day.shares.enumerated().map { index, share in
        let start = base
        base += share.seconds
        return Segment(day: day, share: share, start: index == 0 ? start : min(start + gap, base), end: base,
                       isTop: index == day.shares.count - 1)
      }
    }
  }

  var body: some View {
    let axis = axis
    let top = axis.last ?? 1
    Chart(segments(reaching: top)) { segment in
      BarMark(x: .value("Day", segment.day.slot), yStart: .value("Start", segment.start),
              yEnd: .value("Time", segment.end), width: .fixed(20))
        .foregroundStyle(DevicePalette.color(segment.share.slot))
        .cornerRadius(0)
        .clipShape(UnevenRoundedRectangle(topLeadingRadius: segment.isTop ? 4 : 0, topTrailingRadius: segment.isTop ? 4 : 0))
        .opacity(hovered == nil || hovered == segment.day.date ? 1 : 0.4)
        .accessibilityHidden(true)
    }
    .chartXScale(domain: days.map(\.slot))
    .chartYScale(domain: 0...top)
    .chartXAxis {
      // Every other day back from today.
      AxisMarks(values: days.map(\.slot)) { value in
        AxisValueLabel {
          if (value.index - days.count + 1).isMultiple(of: 2), let date = days.first(where: { $0.slot == value.as(String.self) })?.date {
            Text(verbatim: Formatting.shortDay(date)).foregroundStyle(Color.secondary)
          }
        }
      }
    }
    .chartYAxis {
      AxisMarks(position: .leading, values: axis) { value in
        AxisGridLine().foregroundStyle(Color(nsColor: .separatorColor).opacity(0.6))
        AxisValueLabel {
          if let seconds = value.as(Double.self) {
            Text(verbatim: seconds == 0 ? "0" : Formatting.duration(seconds)).foregroundStyle(Color.secondary)
          }
        }
      }
    }
    .chartOverlay { proxy in
      GeometryReader { geo in
        let plot = proxy.plotFrame.map { geo[$0] } ?? .zero
        // A button over each day's slot, so days without a bar stay quiet and VoiceOver can use them.
        HStack(spacing: 0) {
          ForEach(days) { day in
            Button { onSelect(day.date) } label: {
              Color.clear.contentShape(.rect)
            }
            .buttonStyle(.plain)
            .pointerStyle(.link)
            .onHover { inside in
              if inside { hovered = day.date } else if hovered == day.date { hovered = nil }
            }
            .disabled(day.count == 0)
            .allowsHitTesting(day.count > 0)
            .accessibilityHidden(day.count == 0)
            .accessibilityLabel(Text(verbatim: Self.summary(of: day)))
          }
        }
        .frame(width: plot.width, height: plot.height)
        .offset(x: plot.minX, y: plot.minY)
        if let day = days.first(where: { $0.date == hovered }),
           let x = proxy.position(forX: day.slot) {
          let width: CGFloat = 190
          DayTooltip(day: day)
            .frame(width: width)
            .fixedSize()
            .offset(x: plot.minX + x < geo.size.width / 2 ? plot.minX + x + 18 : plot.minX + x - 18 - width)
            .allowsHitTesting(false)
        }
      }
    }
    .frame(height: Self.plotHeight + 22)
  }

  private static func summary(of day: StreamOverview.Day) -> String {
    let shares = day.shares.map { "\($0.name) \(Formatting.duration($0.seconds))" }
    return ([Formatting.day(day.date)] + shares).joined(separator: ", ")
  }
}

private struct DayTooltip: View {
  let day: StreamOverview.Day

  var body: some View {
    VStack(alignment: .leading, spacing: 5) {
      HStack {
        Text(verbatim: Formatting.day(day.date)).fontWeight(.semibold)
        Spacer(minLength: 10)
        Text("\(day.count) streams").foregroundStyle(.secondary)
      }
      ForEach(day.shares) { share in
        HStack(spacing: 5) {
          RoundedRectangle(cornerRadius: 2).fill(DevicePalette.color(share.slot)).frame(width: 8, height: 8)
          Text(verbatim: share.name).lineLimit(1)
          Spacer(minLength: 10)
          Text(verbatim: Formatting.duration(share.seconds)).monospacedDigit().fixedSize()
        }
      }
    }
    .font(.caption)
    .padding(.horizontal, 10)
    .padding(.vertical, 8)
    .background(Color(nsColor: .windowBackgroundColor), in: .rect(cornerRadius: 8))
    .overlay(RoundedRectangle(cornerRadius: 8).strokeBorder(Color(nsColor: .separatorColor), lineWidth: 0.5))
    .shadow(color: .black.opacity(0.18), radius: 8, y: 3)
  }
}
