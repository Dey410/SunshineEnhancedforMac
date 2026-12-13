import Charts
import HostKit
import SwiftUI

/// Live 60-second telemetry charts for an active stream: Frame Rate (with dynamic target FPS
/// reference line and Y-axis range), Bitrate, and Host Latency when reported.
struct TelemetryChartsView: View {
  let stream: ActiveSession
  let samples: [SessionSample]
  @State private var hoveredSeconds: Double?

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
      idrRequests: stream.idrRequests,
      refInvalidations: stream.refInvalidations
    )]
  }

  private var targetFps: Double {
    Double(max(stream.targetFps, 30))
  }

  var body: some View {
    let series = effectiveSamples
    let latestTime = series.last?.timestamp ?? Date()
    let points = series.filter { latestTime.timeIntervalSince($0.timestamp) <= 60 }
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

    HStack(spacing: 0) {
      MetricSparkChart(
        title: "Frame Rate",
        unit: "fps",
        points: fpsPoints,
        yDomain: fpsLower...fpsUpper,
        referenceValue: targetFps,
        decimals: 1, tint: .blue, hoveredSeconds: $hoveredSeconds
      )
      Divider()
      MetricSparkChart(
        title: "Bitrate",
        unit: "Mbps",
        points: bitratePoints,
        yDomain: 0...bitrateUpper,
        referenceValue: nil,
        decimals: 1, tint: .purple, hoveredSeconds: $hoveredSeconds
      )
      if showLatency {
        Divider()
        MetricSparkChart(
          title: "Host Latency",
          unit: "ms",
          points: latencyPoints,
          yDomain: 0...latencyUpper,
          referenceValue: nil,
          decimals: 1, tint: .teal, hoveredSeconds: $hoveredSeconds
        )
      }
    }
    .fixedSize(horizontal: false, vertical: true)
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
  let tint: Color
  @Binding var hoveredSeconds: Double?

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
      HStack(spacing: 6) {
        Circle().fill(tint).frame(width: 7, height: 7)
        Text(title).font(.callout.weight(.medium)).foregroundStyle(.secondary)
        Spacer()
        if let referenceValue {
          Text("Target \(Int(referenceValue))").font(.caption).foregroundStyle(.secondary)
        }
      }
      HStack(alignment: .firstTextBaseline, spacing: 5) {
        Text(verbatim: format(hoveredPoint?.value ?? currentVal))
          .font(.system(size: 24, weight: .semibold, design: .rounded)).monospacedDigit()
        Text(verbatim: unit).font(.callout).foregroundStyle(.secondary)
      }
      .frame(maxWidth: .infinity, alignment: .leading)

      Chart {
        if let referenceValue {
          RuleMark(y: .value("Target", referenceValue))
            .lineStyle(StrokeStyle(lineWidth: 1, dash: [3, 3]))
            .foregroundStyle(.secondary.opacity(0.45))
        }
        ForEach(points) { point in
          AreaMark(
            x: .value("Time", point.secondsAgo),
            yStart: .value("Baseline", yDomain.lowerBound),
            yEnd: .value("Value", max(yDomain.lowerBound, min(yDomain.upperBound, point.value)))
          )
          .interpolationMethod(.linear)
          .foregroundStyle(
            LinearGradient(colors: [tint.opacity(0.24), tint.opacity(0.02)],
                           startPoint: .top, endPoint: .bottom)
          )

          LineMark(
            x: .value("Time", point.secondsAgo),
            y: .value("Value", max(yDomain.lowerBound, min(yDomain.upperBound, point.value)))
          )
          .interpolationMethod(.linear)
          .lineStyle(StrokeStyle(lineWidth: 1.8, lineCap: .round, lineJoin: .round))
          .foregroundStyle(tint)
        }
        if let hoveredPoint {
          RuleMark(x: .value("Hover", hoveredPoint.secondsAgo))
            .lineStyle(StrokeStyle(lineWidth: 1))
            .foregroundStyle(.secondary.opacity(0.7))
          PointMark(x: .value("Hover", hoveredPoint.secondsAgo),
                    y: .value("Value", max(yDomain.lowerBound, min(yDomain.upperBound, hoveredPoint.value))))
            .symbolSize(24)
            .foregroundStyle(tint)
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
      .frame(height: 56)
      .padding(.vertical, 2)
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
      .foregroundStyle(.secondary)
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 12)
    .frame(maxWidth: .infinity)
  }
}
