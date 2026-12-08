import Charts
import HostKit
import SwiftUI

/// Live 60-second telemetry charts for an active stream: Frame Rate (with dynamic target FPS
/// reference line and Y-axis range), Bitrate, and Host Latency when reported.
struct TelemetryChartsView: View {
  let stream: ActiveSession
  let samples: [SessionSample]
  var hostStats: HostStats = HostStats()

  private var hostLoadText: String? {
    var parts: [String] = []
    if hostStats.cpuPercent >= 0 {
      parts.append("CPU \(Int(hostStats.cpuPercent.rounded()))%")
    }
    if hostStats.gpuPercent >= 0 {
      parts.append("GPU \(Int(hostStats.gpuPercent.rounded()))%")
    }
    if hostStats.ramPercent >= 0 {
      parts.append("RAM \(Int(hostStats.ramPercent.rounded()))%")
    }
    return parts.isEmpty ? nil : parts.joined(separator: " · ")
  }

  private var effectiveSamples: [SessionSample] {
    if !samples.isEmpty {
      return samples
    }
    return [SessionSample(
      timestamp: Date(),
      actualFps: stream.actualFps,
      actualBitrateKbps: stream.actualBitrateKbps,
      encodeLatencyMs: stream.encodeLatencyMs,
      frameIntervalJitterMs: stream.frameIntervalJitterMs,
      clientReportedLosses: stream.clientReportedLosses,
      idrRequests: stream.idrRequests
    )]
  }

  private var targetFps: Double {
    Double(max(stream.targetFps, 30))
  }

  var body: some View {
    let points = effectiveSamples
    let latestTime = points.last?.timestamp ?? Date()
    let fpsPoints = points.map { TelemetryPoint(secondsAgo: $0.timestamp.timeIntervalSince(latestTime), value: $0.actualFps) }
    let bitratePoints = points.map { TelemetryPoint(secondsAgo: $0.timestamp.timeIntervalSince(latestTime), value: $0.actualBitrateKbps / 1000.0) }
    let latencyPoints = points.compactMap { sample -> TelemetryPoint? in
      guard sample.encodeLatencyMs > 0 else { return nil }
      return TelemetryPoint(secondsAgo: sample.timestamp.timeIntervalSince(latestTime), value: sample.encodeLatencyMs)
    }
    let showLatency = !latencyPoints.isEmpty

    let minFpsSample = fpsPoints.map(\.value).min() ?? targetFps
    let fpsLower = max(0, floor(min(targetFps * 0.75, minFpsSample * 0.92)))
    let fpsUpper = max(targetFps * 1.06, (fpsPoints.map(\.value).max() ?? targetFps) * 1.04)

    let maxBitrate = bitratePoints.map(\.value).max() ?? 40
    let bitrateUpper = max(20, ceil((maxBitrate * 1.25) / 10.0) * 10.0)

    let maxLatency = latencyPoints.map(\.value).max() ?? 8
    let latencyUpper = max(10, ceil((maxLatency * 1.35) / 2.0) * 2.0)

    VStack(alignment: .leading, spacing: 8) {
      HStack(alignment: .top, spacing: showLatency ? 12 : 18) {
        MetricSparkChart(
          title: "Frame Rate",
          unit: "fps",
          points: fpsPoints,
          yDomain: fpsLower...fpsUpper,
          referenceValue: targetFps,
          decimals: 0
        )
        MetricSparkChart(
          title: "Bitrate",
          unit: "Mbps",
          points: bitratePoints,
          yDomain: 0...bitrateUpper,
          referenceValue: nil,
          decimals: 1
        )
        if showLatency {
          MetricSparkChart(
            title: "Host Latency",
            unit: "ms",
            points: latencyPoints,
            yDomain: 0...latencyUpper,
            referenceValue: nil,
            decimals: 1
          )
        }
      }
      if let hostLoadText {
        HStack(spacing: 6) {
          Text("Mac Load")
            .foregroundStyle(.tertiary)
          Text(verbatim: hostLoadText)
            .foregroundStyle(.secondary)
            .monospacedDigit()
          Spacer()
        }
        .font(.caption2)
      }
    }
  }
}

private struct TelemetryPoint: Identifiable {
  let secondsAgo: Double  // -60 ... 0
  let value: Double
  var id: Double { secondsAgo }
}

private struct MetricSparkChart: View {
  let title: LocalizedStringKey
  let unit: String
  let points: [TelemetryPoint]
  let yDomain: ClosedRange<Double>
  let referenceValue: Double?
  let decimals: Int
  @State private var hoveredSeconds: Double?

  private var currentVal: Double { points.last?.value ?? 0 }
  private var minVal: Double { points.map(\.value).min() ?? 0 }
  private var maxVal: Double { points.map(\.value).max() ?? 0 }

  private var hoveredPoint: TelemetryPoint? {
    guard let hoveredSeconds, !points.isEmpty else { return nil }
    return points.min { abs($0.secondsAgo - hoveredSeconds) < abs($1.secondsAgo - hoveredSeconds) }
  }

  private func format(_ value: Double) -> String {
    decimals == 0 ? String(Int(value.rounded())) : String(format: "%.\(decimals)f", value)
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 6) {
      HStack(alignment: .firstTextBaseline, spacing: 6) {
        Text(title)
          .font(.caption.weight(.semibold))
          .lineLimit(1)
        Spacer(minLength: 4)
        HStack(alignment: .firstTextBaseline, spacing: 2) {
          Text(verbatim: format(hoveredPoint?.value ?? currentVal))
            .font(.callout.weight(.semibold))
            .monospacedDigit()
          Text(verbatim: unit)
            .font(.caption)
            .foregroundStyle(.secondary)
        }
        .fixedSize()
      }

      Chart {
        if let referenceValue {
          RuleMark(y: .value("Target", referenceValue))
            .lineStyle(StrokeStyle(lineWidth: 1, dash: [3, 3]))
            .foregroundStyle(.secondary.opacity(0.45))
            .annotation(position: .top, alignment: .leading, spacing: 2) {
              Text(verbatim: format(referenceValue))
                .font(.system(size: 9.5))
                .foregroundStyle(.tertiary)
                .monospacedDigit()
                .padding(.leading, 4)
            }
        }
        ForEach(points) { point in
          AreaMark(
            x: .value("Time", point.secondsAgo),
            yStart: .value("Baseline", yDomain.lowerBound),
            yEnd: .value("Value", max(yDomain.lowerBound, min(yDomain.upperBound, point.value)))
          )
          .interpolationMethod(.catmullRom)
          .foregroundStyle(
            LinearGradient(colors: [Color.accentColor.opacity(0.24), Color.accentColor.opacity(0.02)],
                           startPoint: .top, endPoint: .bottom)
          )

          LineMark(
            x: .value("Time", point.secondsAgo),
            y: .value("Value", max(yDomain.lowerBound, min(yDomain.upperBound, point.value)))
          )
          .interpolationMethod(.catmullRom)
          .lineStyle(StrokeStyle(lineWidth: 1.8, lineCap: .round, lineJoin: .round))
          .foregroundStyle(Color.accentColor)
        }
        if let hoveredPoint {
          RuleMark(x: .value("Hover", hoveredPoint.secondsAgo))
            .lineStyle(StrokeStyle(lineWidth: 1))
            .foregroundStyle(.secondary.opacity(0.7))
          PointMark(x: .value("Hover", hoveredPoint.secondsAgo),
                    y: .value("Value", max(yDomain.lowerBound, min(yDomain.upperBound, hoveredPoint.value))))
            .symbolSize(24)
            .foregroundStyle(Color.accentColor)
        }
      }
      .chartXScale(domain: -60...0)
      .chartYScale(domain: yDomain)
      .chartXAxis(.hidden)
      .chartYAxis(.hidden)
      .chartOverlay { proxy in
        GeometryReader { geo in
          Rectangle()
            .fill(.clear)
            .contentShape(.rect)
            .onContinuousHover { phase in
              switch phase {
              case .active(let location):
                if let sec: Double = proxy.value(atX: location.x) {
                  hoveredSeconds = max(-60, min(0, sec))
                }
              case .ended:
                hoveredSeconds = nil
              }
            }
            .overlay(alignment: .topLeading) {
              if let hoveredPoint, let plotX = proxy.position(forX: hoveredPoint.secondsAgo) {
                let secAgo = max(0, Int((-hoveredPoint.secondsAgo).rounded()))
                let timeText = secAgo == 0 ? String(localized: "Now") : String(localized: "\(secAgo)s ago")
                let clampedX = min(max(plotX, 54), max(54, geo.size.width - 54))
                Text(verbatim: "\(format(hoveredPoint.value)) \(unit) · \(timeText)")
                  .font(.caption2.weight(.medium))
                  .monospacedDigit()
                  .padding(.horizontal, 6)
                  .padding(.vertical, 2)
                  .background(.primary, in: .rect(cornerRadius: 4))
                  .foregroundStyle(.background)
                  .position(x: clampedX, y: 12)
                  .allowsHitTesting(false)
              }
            }
        }
      }
      .frame(height: 80)
      .padding(.horizontal, 4)
      .padding(.vertical, 4)
      .background(.quaternary.opacity(0.32), in: .rect(cornerRadius: 8))
      .clipped()

      HStack(spacing: 4) {
        Text("60s ago")
        Spacer(minLength: 4)
        Text("Min \(format(minVal)) · Max \(format(maxVal))")
          .monospacedDigit()
          .lineLimit(1)
        Spacer(minLength: 4)
        Text("Now")
      }
      .font(.caption2)
      .foregroundStyle(.tertiary)
    }
    .frame(maxWidth: .infinity)
  }
}
