import Charts
import HostKit
import SwiftUI

/// Native diagnostics inspector sheet for a completed stream from Recent Streams / Recent Connections.
public struct SessionDetailSheet: View {
  let model: AppModel
  let session: SessionSummary
  @Environment(\.dismiss) private var dismiss
  @State private var detail: SessionDetail?
  @State private var loading = true
  @State private var deleting = false
  @State private var confirmingDelete = false

  public init(model: AppModel, session: SessionSummary, initialDetail: SessionDetail? = nil) {
    self.model = model
    self.session = session
    _detail = State(initialValue: initialDetail)
    _loading = State(initialValue: initialDetail == nil)
  }

  private var effectiveSummary: SessionSummary {
    detail?.summary ?? session
  }

  private var samples: [SessionSample] {
    detail?.samples ?? []
  }

  private var videoSummary: String {
    let s = effectiveSummary
    var parts: [String] = []
    if s.width > 0, s.height > 0 { parts.append("\(s.width) × \(s.height)") }
    if s.targetFps > 0 { parts.append("\(s.targetFps) Hz") }
    if s.displayScale > 0 { parts.append("\(s.displayScale)%") }
    if !s.codec.isEmpty {
      var codecLabel = s.codec
      if s.hdr { codecLabel += " HDR" }
      if s.yuv444 { codecLabel += " 4:4:4" }
      parts.append(codecLabel)
    }
    return parts.isEmpty ? "–" : parts.joined(separator: " · ")
  }

  private var avgRateSummary: String {
    guard !samples.isEmpty else { return "–" }
    let avgFps = samples.map(\.actualFps).reduce(0, +) / Double(samples.count)
    let avgKbps = samples.map(\.actualBitrateKbps).reduce(0, +) / Double(samples.count)
    return Formatting.rate(fps: avgFps, kbps: avgKbps)
  }

  private var networkSummary: String {
    guard !samples.isEmpty else { return "–" }
    let totalLosses = samples.map(\.clientReportedLosses).max() ?? 0
    let maxJitter = samples.map(\.frameIntervalJitterMs).max() ?? 0
    let jitterStr = String(format: "%.1f ms", maxJitter)
    return String(localized: "\(totalLosses) loss · \(jitterStr) jitter")
  }

  private var hostLoadSummary: String? {
    let cpuSamples = samples.map(\.hostCpuPercent).filter { $0 >= 0 }
    let gpuSamples = samples.map(\.hostGpuPercent).filter { $0 >= 0 }
    var parts: [String] = []
    if !cpuSamples.isEmpty {
      let avg = Int((cpuSamples.reduce(0, +) / Double(cpuSamples.count)).rounded())
      parts.append("CPU \(avg)%")
    }
    if !gpuSamples.isEmpty {
      let avg = Int((gpuSamples.reduce(0, +) / Double(gpuSamples.count)).rounded())
      parts.append("GPU \(avg)%")
    }
    return parts.isEmpty ? nil : parts.joined(separator: " · ")
  }

  public var body: some View {
    let s = effectiveSummary
    VStack(alignment: .leading, spacing: 16) {
      HStack(spacing: 12) {
        Image(systemName: Formatting.deviceSymbol(for: s.clientName))
          .font(.system(size: 18, weight: .medium))
          .foregroundStyle(.secondary)
          .frame(width: 40, height: 40)
          .background(.quaternary, in: .rect(cornerRadius: 10))
          .accessibilityHidden(true)

        VStack(alignment: .leading, spacing: 2) {
          HStack(spacing: 8) {
            Text(verbatim: s.clientName.isEmpty ? (s.appName.isEmpty ? "Desktop" : s.appName) : s.clientName)
              .font(.headline)
            if let pathLabel = Formatting.connectionPath(s.connectionPath) {
              Label(pathLabel, systemImage: Formatting.connectionSymbol(s.connectionPath))
                .font(.caption2.weight(.medium))
                .foregroundStyle(.secondary)
                .padding(.horizontal, 7)
                .padding(.vertical, 2)
                .background(.quaternary.opacity(0.65), in: .capsule)
            }
            verdictBadge(s.verdict)
          }
          Text(verbatim: [
            s.appName,
            Formatting.layout(s.layout),
            s.clientAddress,
            Formatting.when(s.startTime),
            Formatting.duration(s.durationSeconds),
          ]
          .compactMap { $0 }
          .filter { !$0.isEmpty }
          .joined(separator: " · "))
            .font(.caption)
            .foregroundStyle(.secondary)
        }

        Spacer()
      }

      LazyVGrid(columns: [GridItem(.flexible(), spacing: 10), GridItem(.flexible(), spacing: 10)], spacing: 10) {
        MetricTile(title: "Video", value: videoSummary)
        MetricTile(title: "Average Rate", value: avgRateSummary)
        MetricTile(title: "Network Quality", value: networkSummary)
        MetricTile(title: "Mac Load", value: hostLoadSummary ?? "–")
      }

      if loading {
        HStack {
          Spacer()
          ProgressView()
            .controlSize(.small)
          Spacer()
        }
        .frame(height: 112)
      } else if samples.count >= 2 {
        HistoryChartsPair(samples: samples, targetFps: Double(max(s.targetFps, 30)))
      } else {
        Text("No detailed telemetry samples were recorded for this session.")
          .font(.callout)
          .foregroundStyle(.secondary)
          .frame(maxWidth: .infinity, alignment: .center)
          .padding(.vertical, 20)
          .background(.quaternary.opacity(0.32), in: .rect(cornerRadius: 8))
      }

      Divider()

      HStack {
        Button(role: .destructive) {
          confirmingDelete = true
        } label: {
          Text("Delete Record")
            .foregroundStyle(.red)
        }
        .disabled(deleting)

        Spacer()

        Button("Done") {
          dismiss()
        }
        .buttonStyle(.borderedProminent)
        .keyboardShortcut(.defaultAction)
      }
    }
    .padding(20)
    .frame(width: 540)
    .alert("Delete this session record?", isPresented: $confirmingDelete) {
      Button("Cancel", role: .cancel) {}
      Button("Delete", role: .destructive) {
        deleting = true
        Task {
          let removed = await model.deleteSession(uuid: s.uuid)
          deleting = false
          if removed { dismiss() }
        }
      }
    } message: {
      Text("This removes the session and its telemetry samples from history.")
    }
    .task(id: session.uuid) {
      if detail != nil { return }
      loading = true
      detail = await model.loadSessionDetail(uuid: session.uuid)
      loading = false
    }
  }

  @ViewBuilder private func verdictBadge(_ verdict: String) -> some View {
    switch verdict.lowercased() {
    case "healthy":
      Label("Healthy", systemImage: "checkmark.circle.fill")
        .font(.caption2.weight(.medium))
        .foregroundStyle(.green)
        .padding(.horizontal, 7)
        .padding(.vertical, 2)
        .background(Color.green.opacity(0.12), in: .capsule)
    case "degraded":
      Label("Degraded", systemImage: "exclamationmark.triangle.fill")
        .font(.caption2.weight(.medium))
        .foregroundStyle(.orange)
        .padding(.horizontal, 7)
        .padding(.vertical, 2)
        .background(Color.orange.opacity(0.14), in: .capsule)
    case "failed":
      Label("Interrupted", systemImage: "xmark.circle.fill")
        .font(.caption2.weight(.medium))
        .foregroundStyle(.red)
        .padding(.horizontal, 7)
        .padding(.vertical, 2)
        .background(Color.red.opacity(0.14), in: .capsule)
    default:
      EmptyView()
    }
  }
}

private struct HistoryChartsPair: View {
  let samples: [SessionSample]
  let targetFps: Double

  var body: some View {
    let fpsVals = samples.map(\.actualFps)
    let fpsLower = max(0, floor(min(targetFps * 0.75, (fpsVals.min() ?? targetFps) * 0.92)))
    let fpsUpper = max(targetFps * 1.06, (fpsVals.max() ?? targetFps) * 1.04)

    let bitrateVals = samples.map { $0.actualBitrateKbps / 1000.0 }
    let bitrateUpper = max(20, ceil(((bitrateVals.max() ?? 40) * 1.25) / 10.0) * 10.0)

    let latencyVals = samples.map(\.encodeLatencyMs)
    let showLatency = latencyVals.contains { $0 > 0 }
    let latencyUpper = max(10, ceil(((latencyVals.max() ?? 8) * 1.35) / 2.0) * 2.0)

    HStack(spacing: showLatency ? 10 : 14) {
      miniChart(title: "Frame Rate", unit: "fps", values: fpsVals, yDomain: fpsLower...fpsUpper, decimals: 0)
      miniChart(title: "Bitrate", unit: "Mbps", values: bitrateVals, yDomain: 0...bitrateUpper, decimals: 1)
      if showLatency {
        miniChart(title: "Host Latency", unit: "ms", values: latencyVals, yDomain: 0...latencyUpper, decimals: 1)
      }
    }
  }

  private func miniChart(title: LocalizedStringKey, unit: String, values: [Double],
                         yDomain: ClosedRange<Double>, decimals: Int) -> some View {
    let avg = values.reduce(0, +) / Double(max(values.count, 1))
    let avgStr = decimals == 0 ? String(Int(avg.rounded())) : String(format: "%.\(decimals)f", avg)
    return VStack(alignment: .leading, spacing: 5) {
      HStack {
        Text(title)
          .font(.caption.weight(.semibold))
        Spacer()
        Text(verbatim: "\(avgStr) \(unit)")
          .font(.caption.weight(.medium))
          .foregroundStyle(.secondary)
          .monospacedDigit()
      }
      Chart {
        ForEach(Array(values.enumerated()), id: \.offset) { idx, val in
          let clamped = max(yDomain.lowerBound, min(yDomain.upperBound, val))
          AreaMark(x: .value("Index", idx), yStart: .value("Base", yDomain.lowerBound), yEnd: .value("Val", clamped))
            .interpolationMethod(.catmullRom)
            .foregroundStyle(LinearGradient(colors: [Color.accentColor.opacity(0.22), Color.accentColor.opacity(0.02)],
                                            startPoint: .top, endPoint: .bottom))
          LineMark(x: .value("Index", idx), y: .value("Val", clamped))
            .interpolationMethod(.catmullRom)
            .lineStyle(StrokeStyle(lineWidth: 1.6, lineCap: .round, lineJoin: .round))
            .foregroundStyle(Color.accentColor)
        }
      }
      .chartYScale(domain: yDomain)
      .chartXAxis(.hidden)
      .chartYAxis(.hidden)
      .frame(height: 76)
      .padding(4)
      .background(.quaternary.opacity(0.32), in: .rect(cornerRadius: 8))
      .clipped()
    }
    .frame(maxWidth: .infinity)
  }
}
