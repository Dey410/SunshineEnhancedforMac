import Charts
import HostKit
import SwiftUI

/// Native diagnostics inspector sheet for a completed stream from Recent Streams / Recent Connections.
public struct SessionDetailSheet: View {
  let model: AppModel
  let session: SessionSummary
  /// Called after the stream was deleted.
  let onDelete: () -> Void
  @Environment(\.dismiss) private var dismiss
  @State private var detail: SessionDetail?
  @State private var loading = true
  @State private var deleting = false
  @State private var confirmingDelete = false

  public init(model: AppModel, session: SessionSummary, initialDetail: SessionDetail? = nil,
              onDelete: @escaping () -> Void = {}) {
    self.model = model
    self.session = session
    self.onDelete = onDelete
    _detail = State(initialValue: initialDetail)
    _loading = State(initialValue: initialDetail == nil)
  }

  public var body: some View {
    let summary = detail?.summary ?? session
    let samples = detail?.samples ?? []
    VStack(alignment: .leading, spacing: 16) {
      StreamHeader(session: summary)
      VerdictNote(verdict: summary.verdict, reasons: StreamVerdict(samples))
      StreamMetrics(session: summary, samples: samples)

      if loading {
        HStack {
          Spacer()
          ProgressView()
            .controlSize(.small)
          Spacer()
        }
        .frame(height: 112)
      } else if samples.count >= 2 {
        HistoryChartsPair(samples: samples, targetFps: Double(max(summary.targetFps, 30)))
      } else {
        NoSamplesNote()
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
    .modifier(DeleteStreamConfirmation(model: model, session: session, isPresented: $confirmingDelete, deleting: $deleting) {
      onDelete()
      dismiss()
    })
    .task(id: session.uuid) {
      if detail != nil { return }
      loading = true
      detail = await model.loadSessionDetail(uuid: session.uuid)
      loading = false
    }
  }
}

private struct HistoryChartsPair: View {
  let samples: [SessionSample]
  let targetFps: Double

  var body: some View {
    let points = StreamPoint.points(from: samples)
    let fpsVals = points.map(\.fps)
    let fpsLower = max(0, floor(min(targetFps * 0.75, (fpsVals.min() ?? targetFps) * 0.92)))
    let fpsUpper = max(targetFps * 1.06, (fpsVals.max() ?? targetFps) * 1.04)

    let bitrateVals = points.map(\.mbps)
    let bitrateUpper = max(20, ceil(((bitrateVals.max() ?? 40) * 1.25) / 10.0) * 10.0)

    let latencyVals = points.map(\.latencyMs)
    let showLatency = latencyVals.contains { $0 > 0 }
    let latencyUpper = max(10, ceil(((latencyVals.max() ?? 8) * 1.35) / 2.0) * 2.0)

    HStack(spacing: showLatency ? 10 : 14) {
      miniChart(title: "Frame Rate", unit: "fps", values: fpsVals, average: average(\.actualFps), yDomain: fpsLower...fpsUpper, decimals: 0)
      miniChart(title: "Bitrate", unit: "Mbps", values: bitrateVals, average: average(\.actualBitrateKbps) / 1000, yDomain: 0...bitrateUpper, decimals: 1)
      if showLatency {
        miniChart(title: "Host Latency", unit: "ms", values: latencyVals, average: average(\.encodeLatencyMs), yDomain: 0...latencyUpper, decimals: 1)
      }
    }
  }

  private func average(_ value: KeyPath<SessionSample, Double>) -> Double {
    samples.reduce(0) { $0 + $1[keyPath: value] } / Double(max(samples.count, 1))
  }

  /// - Parameter average: The average of every sample, which the values drawn can't give.
  private func miniChart(title: LocalizedStringKey, unit: String, values: [Double], average avg: Double,
                         yDomain: ClosedRange<Double>, decimals: Int) -> some View {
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
