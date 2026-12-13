import Charts
import HostKit
import SwiftUI

/// Why the service calls a stream healthy or not, read from its samples. This follows the rule in
/// `process_end_at` (session_history_storage.cpp): one slow sample is enough, while a few
/// interruptions are normal.
struct StreamVerdict: Equatable {
  /// Host latency above this many milliseconds counts as slow.
  static let slowMs = 16.0

  var samples = 0
  var slow = 0
  var slowestMs = 0.0
  var interruptions = 0
  var minutes = 0.0

  init(_ samples: [SessionSample]) {
    self.samples = samples.count
    slow = samples.count { $0.encodeLatencyMs > Self.slowMs }
    slowestMs = samples.map(\.encodeLatencyMs).max() ?? 0
    interruptions = samples.map(\.interruptions).max() ?? 0
    if let first = samples.first, let last = samples.last {
      minutes = last.timestamp.timeIntervalSince(first.timestamp) / 60
    }
  }

  /// The share of slow samples, such as `0.2%`, or `<0.1%` when it would round to nothing.
  var slowShare: String {
    let percent = samples == 0 ? 0 : Double(slow) / Double(samples) * 100
    return percent > 0 && percent < 0.1 ? "<0.1%" : String(format: "%.1f%%", percent)
  }

  /// What the samples say about the service's verdict, or nil when they don't explain it.
  func explanation(for verdict: String) -> String? {
    guard samples > 0 else { return nil }
    if slow == 0, interruptions == 0 {
      return verdict == "healthy" ? String(localized: "No packet loss, and host latency never passed 16 ms.") : nil
    }
    var parts: [String] = []
    if interruptions > 0 {
      if minutes > 1, Double(interruptions) / minutes >= 0.1 {
        let rate = String(format: "%.1f", Double(interruptions) / minutes)
        parts.append(String(localized: "The picture was interrupted \(interruptions) times, \(rate) a minute on average."))
      } else {
        parts.append(String(localized: "The picture was interrupted \(interruptions) times."))
      }
    }
    if slow > 0 {
      let peak = String(format: "%.0f", slowestMs)
      parts.append(String(localized: "Host latency passed 16 ms in \(slowShare) of samples (\(slow) of \(samples)), \(peak) ms at most."))
    }
    return parts.joined(separator: "\n")
  }
}

/// A stretch of a stream drawn as one point, so a stream of hours stays quick to draw.
struct StreamPoint: Identifiable, Equatable {
  var time: Date
  var fps: Double
  var mbps: Double
  /// The slowest sample of the stretch: an average would hide the short peaks people feel.
  var latencyMs: Double
  var id: Date { time }

  /// Whole minutes to name on the time axis, at most six, or the start of a stream too short to
  /// have any.
  static func axisTimes(in domain: ClosedRange<Date>, calendar: Calendar = .current) -> [Date] {
    let length = domain.upperBound.timeIntervalSince(domain.lowerBound)
    let steps: [Double] = [1, 2, 5, 10, 15, 30, 60, 120, 240, 480]
    let step = (steps.first { length / ($0 * 60) <= 6 } ?? 1440) * 60
    let day = calendar.startOfDay(for: domain.lowerBound)
    let first = day.addingTimeInterval((domain.lowerBound.timeIntervalSince(day) / step).rounded(.up) * step)
    let times = Array(stride(from: first, through: domain.upperBound, by: step))
    return times.isEmpty ? [domain.lowerBound] : times
  }

  static func points(from samples: [SessionSample], limit: Int = 240) -> [StreamPoint] {
    let size = max(1, Int((Double(samples.count) / Double(limit)).rounded(.up)))
    return stride(from: 0, to: samples.count, by: size).map { start in
      let part = samples[start..<min(start + size, samples.count)]
      let count = Double(part.count)
      return StreamPoint(time: part[start].timestamp, fps: part.reduce(0) { $0 + $1.actualFps } / count,
                         mbps: part.reduce(0) { $0 + $1.actualBitrateKbps } / count / 1000,
                         latencyMs: part.map(\.encodeLatencyMs).max() ?? 0)
    }
  }
}

/// The word and symbol for how a stream went.
struct VerdictLabel: View {
  let verdict: String

  static func color(_ verdict: String) -> Color {
    switch verdict {
    case "healthy": .green
    case "degraded": .orange
    case "failed": .red
    default: .secondary
    }
  }

  var body: some View {
    switch verdict {
    case "healthy": Label("Healthy", systemImage: "checkmark.circle.fill")
    case "degraded": Label("Degraded", systemImage: "exclamationmark.triangle.fill")
    case "failed": Label("Heavy Packet Loss", systemImage: "xmark.circle.fill")
    default: EmptyView()
    }
  }
}

/// How a stream went and why, in one line.
struct VerdictNote: View {
  let verdict: String
  let reasons: StreamVerdict

  var body: some View {
    if ["healthy", "degraded", "failed"].contains(verdict) {
      HStack(alignment: .firstTextBaseline, spacing: 8) {
        VerdictLabel(verdict: verdict)
          .fontWeight(.semibold)
          .foregroundStyle(VerdictLabel.color(verdict))
          .fixedSize()
        if let reason = reasons.explanation(for: verdict) {
          Text(verbatim: reason)
            .foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
        }
        Spacer(minLength: 0)
      }
      .font(.callout)
      .padding(.horizontal, 12)
      .padding(.vertical, 9)
      .background(VerdictLabel.color(verdict).opacity(0.1), in: .rect(cornerRadius: 8))
    }
  }
}

/// The device, connection and time of a stream.
struct StreamHeader: View {
  let session: SessionSummary

  var body: some View {
    HStack(spacing: 12) {
      Image(systemName: Formatting.deviceSymbol(for: session.clientName))
        .font(.system(size: 18, weight: .medium))
        .foregroundStyle(.secondary)
        .frame(width: 40, height: 40)
        .background(.quaternary, in: .rect(cornerRadius: 10))
        .accessibilityHidden(true)

      VStack(alignment: .leading, spacing: 2) {
        HStack(spacing: 8) {
          Text(verbatim: session.clientName.isEmpty ? (session.appName.isEmpty ? "Desktop" : session.appName) : session.clientName)
            .font(.headline)
            .lineLimit(1)
          if let path = Formatting.connectionPath(session.connectionPath) {
            Label(path, systemImage: Formatting.connectionSymbol(session.connectionPath))
              .font(.caption2.weight(.medium))
              .foregroundStyle(.secondary)
              .padding(.horizontal, 7)
              .padding(.vertical, 2)
              .background(.quaternary.opacity(0.65), in: .capsule)
              .fixedSize()
          }
        }
        Text(verbatim: [
          Formatting.when(session.startTime),
          Formatting.duration(session.durationSeconds),
          Formatting.shown(app: session.appName, layout: session.layout),
          LinkProbe.plain(session.clientAddress),
        ]
        .compactMap { $0 }
        .filter { !$0.isEmpty }
        .joined(separator: " · "))
          .font(.caption)
          .foregroundStyle(.secondary)
          .textSelection(.enabled)
      }
      Spacer(minLength: 0)
    }
  }
}

/// A stream's picture, rates, network and load.
struct StreamMetrics: View {
  let session: SessionSummary
  let samples: [SessionSample]

  private var video: String {
    var parts: [String] = []
    if session.width > 0, session.height > 0 { parts.append("\(session.width) × \(session.height)") }
    if session.targetFps > 0 { parts.append("\(session.targetFps) Hz") }
    if session.displayScale > 0 { parts.append("\(session.displayScale)%") }
    if !session.codec.isEmpty {
      parts.append(session.codec + (session.hdr ? " HDR" : "") + (session.yuv444 ? " 4:4:4" : ""))
    }
    return parts.isEmpty ? "–" : parts.joined(separator: " · ")
  }

  private var rate: String {
    guard !samples.isEmpty else { return "–" }
    return Formatting.rate(fps: average(samples.map(\.actualFps)), kbps: average(samples.map(\.actualBitrateKbps)))
  }

  private var network: String {
    guard !samples.isEmpty else { return "–" }
    let interruptions = samples.map(\.interruptions).max() ?? 0
    let jitter = String(format: "%.1f ms", samples.map(\.frameIntervalJitterMs).max() ?? 0)
    return String(localized: "\(interruptions) interruptions · \(jitter) jitter")
  }

  private var load: String {
    let parts = [("CPU", samples.map(\.hostCpuPercent)), ("GPU", samples.map(\.hostGpuPercent))].compactMap { name, values in
      let known = values.filter { $0 >= 0 }
      return known.isEmpty ? nil : "\(name) \(Int(average(known).rounded()))%"
    }
    return parts.isEmpty ? "–" : parts.joined(separator: " · ")
  }

  private func average(_ values: [Double]) -> Double {
    values.reduce(0, +) / Double(max(values.count, 1))
  }

  var body: some View {
    LazyVGrid(columns: [GridItem(.flexible(), spacing: 10), GridItem(.flexible(), spacing: 10)], spacing: 10) {
      MetricTile(title: "Video", value: video)
      MetricTile(title: "Average Rate", value: rate)
      MetricTile(title: "Network Quality", value: network)
      MetricTile(title: "Mac Load", value: load)
    }
  }
}

/// Deletes a stream's record once the user confirms.
struct DeleteStreamConfirmation: ViewModifier {
  let model: AppModel
  let session: SessionSummary
  @Binding var isPresented: Bool
  @Binding var deleting: Bool
  let onDelete: () -> Void

  func body(content: Content) -> some View {
    content.alert("Delete this session record?", isPresented: $isPresented) {
      Button("Cancel", role: .cancel) {}
      Button("Delete", role: .destructive) {
        deleting = true
        Task {
          let removed = await model.deleteSession(uuid: session.uuid)
          deleting = false
          if removed { onDelete() }
        }
      }
    } message: {
      Text("This removes the session and its telemetry samples from history.")
    }
  }
}

/// Everything about one ended stream, beside the list it was chosen from.
struct StreamDetailPane: View {
  let model: AppModel
  let session: SessionSummary
  let onDelete: () -> Void
  @State private var detail: SessionDetail?
  @State private var loading: Bool
  @State private var confirmingDelete = false
  @State private var deleting = false

  init(model: AppModel, session: SessionSummary, initialDetail: SessionDetail? = nil, onDelete: @escaping () -> Void = {}) {
    self.model = model
    self.session = session
    self.onDelete = onDelete
    _detail = State(initialValue: initialDetail)
    _loading = State(initialValue: initialDetail == nil)
  }

  var body: some View {
    let summary = detail?.summary ?? session
    let samples = detail?.samples ?? []
    ScrollView {
      VStack(alignment: .leading, spacing: 14) {
        HStack(spacing: 12) {
          StreamHeader(session: summary)
          Button { confirmingDelete = true } label: { Image(systemName: "trash") }
            .buttonStyle(.borderless)
            .help("Delete Record")
            .accessibilityLabel(Text("Delete Record"))
            .disabled(deleting)
        }
        VerdictNote(verdict: summary.verdict, reasons: StreamVerdict(samples))
        StreamMetrics(session: summary, samples: samples)
        if loading {
          ProgressView().controlSize(.small).frame(maxWidth: .infinity, minHeight: 200)
        } else if samples.count >= 2 {
          StreamTimeline(samples: samples, targetFps: Double(summary.targetFps))
        } else {
          NoSamplesNote()
        }
      }
      .frame(maxWidth: 860)
      .padding(20)
      .frame(maxWidth: .infinity)
    }
    .modifier(DeleteStreamConfirmation(model: model, session: session, isPresented: $confirmingDelete,
                                       deleting: $deleting, onDelete: onDelete))
    .task(id: session.uuid) {
      guard detail == nil else { return }
      let loaded = await model.loadSessionDetail(uuid: session.uuid)
      guard !Task.isCancelled else { return }
      detail = loaded
      loading = false
    }
  }
}

struct NoSamplesNote: View {
  var body: some View {
    Text("No detailed telemetry samples were recorded for this session.")
      .font(.callout)
      .foregroundStyle(.secondary)
      .frame(maxWidth: .infinity, alignment: .center)
      .padding(.vertical, 20)
      .background(.quaternary.opacity(0.32), in: .rect(cornerRadius: 8))
  }
}

/// Frame rate, bitrate and host latency over a stream, one above the other on one time axis.
private struct StreamTimeline: View {
  let points: [StreamPoint]
  /// Averages of every sample, not of the points drawn.
  let averages: (fps: Double, mbps: Double)
  let targetFps: Double
  @State private var hovered: Date?

  init(samples: [SessionSample], targetFps: Double) {
    points = StreamPoint.points(from: samples)
    let count = Double(max(samples.count, 1))
    averages = (samples.reduce(0) { $0 + $1.actualFps } / count, samples.reduce(0) { $0 + $1.actualBitrateKbps } / count / 1000)
    self.targetFps = targetFps
  }

  private var hoveredPoint: StreamPoint? {
    guard let hovered else { return nil }
    return points.min { abs($0.time.timeIntervalSince(hovered)) < abs($1.time.timeIntervalSince(hovered)) }
  }

  var body: some View {
    let latency = points.filter { $0.latencyMs > 0 }
    SurfaceCard(padding: 0) {
      track(title: "Frame Rate", unit: "fps", tint: .blue, points: points, value: \.fps, decimals: 0,
            average: averages.fps, least: targetFps, showsTime: false)
      Divider()
      track(title: "Bitrate", unit: "Mbps", tint: .purple, points: points, value: \.mbps, decimals: 1,
            average: averages.mbps, least: 4, showsTime: latency.isEmpty)
      if !latency.isEmpty {
        Divider()
        track(title: "Host Latency", unit: "ms", tint: .teal, points: latency, value: \.latencyMs, decimals: 1,
              least: StreamVerdict.slowMs * 1.5, limit: StreamVerdict.slowMs, showsTime: true)
      }
    }
  }

  private func track(title: LocalizedStringKey, unit: String, tint: Color, points: [StreamPoint],
                     value: KeyPath<StreamPoint, Double>, decimals: Int, average: Double = 0, least: Double, limit: Double? = nil,
                     showsTime: Bool) -> some View {
    TimelineTrack(title: title, unit: unit, tint: tint, points: points, value: value, decimals: decimals,
                  average: average, least: least, limit: limit, showsTime: showsTime,
                  domain: self.points[0].time...self.points[self.points.count - 1].time,
                  hoveredPoint: hoveredPoint, hovered: $hovered)
  }
}

private struct TimelineTrack: View {
  let title: LocalizedStringKey
  let unit: String
  let tint: Color
  let points: [StreamPoint]
  let value: KeyPath<StreamPoint, Double>
  let decimals: Int
  /// Shown when there is no limit to compare a peak with.
  let average: Double
  /// The least the value axis reaches.
  let least: Double
  /// The value above which a point counts as a problem.
  let limit: Double?
  let showsTime: Bool
  let domain: ClosedRange<Date>
  let hoveredPoint: StreamPoint?
  @Binding var hovered: Date?

  private func text(_ value: Double) -> String {
    "\(String(format: "%.\(decimals)f", value)) \(unit)"
  }

  var body: some View {
    let values = points.map { $0[keyPath: value] }
    let peak = values.max() ?? 0
    let top = max(least, peak) * 1.08
    VStack(alignment: .leading, spacing: 6) {
      HStack(spacing: 6) {
        Text(title).fontWeight(.semibold)
        if let limit, peak > limit {
          HStack(spacing: 4) {
            Circle().fill(.orange).frame(width: 6, height: 6)
            Text("Over \(Int(limit)) ms")
          }
          .foregroundStyle(.secondary)
        }
        Spacer(minLength: 8)
        Group {
          if let hoveredPoint {
            Text(verbatim: "\(Formatting.time(hoveredPoint.time)) · \(text(hoveredPoint[keyPath: value]))")
          } else if limit != nil {
            Text("Peak \(text(peak))")
          } else {
            Text("Average \(text(average))")
          }
        }
        .foregroundStyle(.secondary)
        .monospacedDigit()
      }
      .font(.caption)

      Chart {
        ForEach(points) { point in
          AreaMark(x: .value("Time", point.time), y: .value("Value", point[keyPath: value]))
            .foregroundStyle(tint.opacity(0.1))
          LineMark(x: .value("Time", point.time), y: .value("Value", point[keyPath: value]))
            .lineStyle(StrokeStyle(lineWidth: 1.5, lineCap: .round, lineJoin: .round))
            .foregroundStyle(tint)
        }
        if let limit {
          RuleMark(y: .value("Limit", limit))
            .lineStyle(StrokeStyle(lineWidth: 1, dash: [6, 4]))
            .foregroundStyle(Color.secondary)
          ForEach(points.filter { $0[keyPath: value] > limit }) { point in
            PointMark(x: .value("Time", point.time), y: .value("Value", point[keyPath: value]))
              .symbolSize(34)
              .foregroundStyle(.orange)
          }
        }
        if let hoveredPoint {
          RuleMark(x: .value("Time", hoveredPoint.time))
            .lineStyle(StrokeStyle(lineWidth: 1))
            .foregroundStyle(Color.secondary.opacity(0.7))
        }
      }
      .chartXScale(domain: domain)
      .chartYScale(domain: 0...top)
      .chartYAxis {
        AxisMarks(position: .trailing, values: .automatic(desiredCount: 3)) { mark in
          AxisGridLine().foregroundStyle(Color(nsColor: .separatorColor).opacity(0.6))
          AxisValueLabel {
            if let number = mark.as(Double.self) {
              // The tracks share one time axis, so their plots must be equally wide.
              Text(verbatim: number.formatted()).foregroundStyle(Color.secondary).frame(width: 26, alignment: .leading)
            }
          }
        }
      }
      .chartXAxis {
        AxisMarks(values: StreamPoint.axisTimes(in: domain)) { mark in
          AxisGridLine().foregroundStyle(Color(nsColor: .separatorColor).opacity(0.4))
          if showsTime {
            AxisValueLabel {
              if let time = mark.as(Date.self) {
                Text(verbatim: Formatting.time(time)).foregroundStyle(Color.secondary)
              }
            }
          }
        }
      }
      .chartOverlay { proxy in
        GeometryReader { geo in
          Rectangle()
            .fill(.clear)
            .contentShape(.rect)
            .onContinuousHover { phase in
              if case .active(let location) = phase, let plot = proxy.plotFrame {
                hovered = proxy.value(atX: location.x - geo[plot].minX)
              } else {
                hovered = nil
              }
            }
        }
      }
      .frame(height: showsTime ? 98 : 80)
    }
    .padding(.horizontal, 16)
    .padding(.vertical, 12)
  }
}
