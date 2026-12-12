import HostKit
import SwiftUI

/// What can be changed while a stream runs: its bitrate, live tuning, a timer and a fresh frame.
struct LiveControlsBar: View {
  let model: AppModel
  let stream: ActiveSession
  @State private var bitrateDraftMbps: Double = 40
  @State private var editingBitrate = false
  @State private var applyingBitrate = false
  @State private var idrSent = false
  @State private var showingTuningPopover = false
  @State private var showingTimerPopover = false
  @State private var timerMinutes = 60
  @State private var timerAction: StreamTimerAction = .notify

  private static let timerPresets = [15, 30, 60, 90, 120]
  private static let scalePresets = [100, 125, 150, 175, 200, 250, 300]
  private static let fecPresets = [0, 10, 20, 35, 50]

  private var maxBitrateMbps: Double {
    model.liveBitrateCeilingMbps(for: stream)
  }

  private var targetBitrateMbps: Double {
    let kbps = stream.encoderBitrateKbps > 0 ? stream.encoderBitrateKbps : Int(stream.actualBitrateKbps.rounded())
    return max(5, min(maxBitrateMbps, (Double(kbps) / 1000.0).rounded()))
  }

  private var activeBitrateMbps: Double {
    editingBitrate ? min(bitrateDraftMbps, maxBitrateMbps) : targetBitrateMbps
  }

  var body: some View {
    HStack(spacing: 12) {
      HStack(spacing: 8) {
        Text("Target Bitrate")
          .font(.caption.weight(.medium))
          .foregroundStyle(.secondary)
          .fixedSize()
        let step = AppModel.liveBitrateStepMbps(ceiling: maxBitrateMbps)
        Slider(
          value: Binding(
            get: { activeBitrateMbps },
            set: { newVal in
              editingBitrate = true
              bitrateDraftMbps = max(5, min(maxBitrateMbps, (newVal / step).rounded() * step))
            }
          ),
          in: 5...maxBitrateMbps,
          onEditingChanged: { editing in
            if !editing, editingBitrate {
              let targetKbps = Int(bitrateDraftMbps) * 1000
              applyingBitrate = true
              Task {
                await model.setLiveBitrate(kbps: targetKbps, for: stream)
                applyingBitrate = false
                editingBitrate = false
              }
            }
          }
        )
        .frame(width: 150)
        .controlSize(.small)
        .disabled(applyingBitrate)

        HStack(spacing: 2) {
          Text(verbatim: "\(Int(activeBitrateMbps))")
            .font(.caption.weight(.semibold))
            .monospacedDigit()
          Text(verbatim: "/ \(Int(maxBitrateMbps)) Mbps")
            .font(.caption)
            .foregroundStyle(.secondary)
            .monospacedDigit()
        }
        .fixedSize()
        .help(model.config?.maxBitrateKbps == 0
              ? String(localized: "Slider defaults to 50 Mbps when Max Bitrate is Unlimited. Raise Max Bitrate in Display settings for higher values.")
              : String(localized: "Upper limit follows Max Bitrate in Display settings."))
      }

      Spacer(minLength: 8)

      Button {
        showingTuningPopover.toggle()
      } label: {
        Label("Live Tuning", systemImage: "slider.horizontal.3")
      }
      .controlSize(.small)
      .popover(isPresented: $showingTuningPopover, arrowEdge: .bottom) {
        liveTuningPopover
      }

      Button {
        showingTimerPopover.toggle()
      } label: {
        if model.streamTimerEndsAt != nil {
          let mins = model.streamTimerRemainingSeconds / 60
          let secs = model.streamTimerRemainingSeconds % 60
          Label(String(format: "%d:%02d", mins, secs), systemImage: "timer")
            .monospacedDigit()
        } else {
          Label("Timer", systemImage: "timer")
        }
      }
      .tint(model.streamTimerEndsAt != nil ? .accentColor : nil)
      .controlSize(.small)
      .popover(isPresented: $showingTimerPopover, arrowEdge: .bottom) {
        streamTimerPopover
      }

      Button {
        Task {
          if await model.requestKeyframe() {
            idrSent = true
            try? await Task.sleep(for: .seconds(1.4))
            idrSent = false
          }
        }
      } label: {
        Label(idrSent ? String(localized: "Frame Refreshed") : String(localized: "Refresh Frame"),
              systemImage: idrSent ? "checkmark" : "arrow.clockwise")
      }
      .controlSize(.small)
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 10)
  }

  private var liveTuningPopover: some View {
    let cfg = model.config ?? ServiceConfig()
    let disabled = model.phase != .running || model.config == nil
    let currentScale = model.currentLiveScale(for: stream)
    let currentFec = cfg.fecPercentage

    return VStack(alignment: .leading, spacing: 12) {
      Text("Live Tuning")
        .font(.headline)

      VStack(alignment: .leading, spacing: 10) {
        HStack {
          Text("UI Scale")
            .font(.callout)
          Spacer(minLength: 8)
          Picker("UI Scale", selection: Binding(
            get: { currentScale },
            set: { val in Task { await model.setLiveScale(val, for: stream) } }
          )) {
            Text("Auto").tag(-1)
            ForEach(Self.scalePresets, id: \.self) { pct in
              Text(verbatim: "\(pct)%").tag(pct)
            }
            if currentScale >= 100, !Self.scalePresets.contains(currentScale) {
              Text(verbatim: "\(currentScale)%").tag(currentScale)
            }
          }
          .labelsHidden()
          .controlSize(.small)
          .fixedSize()
          .disabled(disabled)
        }

        HStack {
          Text("FEC Packet Protection")
            .font(.callout)
          Spacer(minLength: 8)
          Picker("FEC Packet Protection", selection: Binding(
            get: { currentFec },
            set: { val in Task { await model.setFecPercentage(val) } }
          )) {
            Text("Off").tag(0)
            ForEach(Self.fecPresets.filter { $0 > 0 }, id: \.self) { pct in
              Text(verbatim: "\(pct)%").tag(pct)
            }
            if !Self.fecPresets.contains(currentFec) {
              Text(verbatim: "\(currentFec)%").tag(currentFec)
            }
          }
          .labelsHidden()
          .controlSize(.small)
          .fixedSize()
          .disabled(disabled)
        }

        Toggle(isOn: Binding(
          get: { cfg.hostAdaptivePacing },
          set: { val in Task { await model.setHostAdaptivePacing(val) } }
        )) {
          Text("Adaptive Packet Pacing")
            .font(.callout)
        }
        .toggleStyle(.switch)
        .controlSize(.small)
        .disabled(disabled)
      }

      Text("Changes apply immediately without disconnecting.")
        .font(.caption)
        .foregroundStyle(.secondary)
    }
    .padding(14)
    .frame(width: 280)
  }

  private var streamTimerPopover: some View {
    VStack(alignment: .leading, spacing: 12) {
      Text("Stream Timer")
        .font(.headline)

      if model.streamTimerEndsAt != nil {
        let mins = model.streamTimerRemainingSeconds / 60
        let secs = model.streamTimerRemainingSeconds % 60
        HStack(spacing: 10) {
          Image(systemName: "timer")
            .font(.title3)
            .foregroundStyle(.tint)
          VStack(alignment: .leading, spacing: 2) {
            Text(verbatim: String(format: "%02d:%02d", mins, secs))
              .font(.title3.weight(.semibold))
              .monospacedDigit()
            Text(model.streamTimerAction == .disconnect
                 ? String(localized: "Will disconnect active streams when finished.")
                 : String(localized: "Will notify you when finished."))
              .font(.caption)
              .foregroundStyle(.secondary)
              .fixedSize(horizontal: false, vertical: true)
          }
        }
        HStack {
          Spacer()
          Button("Cancel Timer") {
            model.cancelStreamTimer()
            showingTimerPopover = false
          }
          .controlSize(.small)
        }
      } else {
        VStack(alignment: .leading, spacing: 8) {
          Picker("Duration", selection: $timerMinutes) {
            ForEach(Self.timerPresets, id: \.self) { m in
              Text("\(m) min").tag(m)
            }
          }
          Picker("When Finished", selection: $timerAction) {
            Text("Notify Only").tag(StreamTimerAction.notify)
            Text("Disconnect All Streams").tag(StreamTimerAction.disconnect)
          }
        }
        .controlSize(.small)

        HStack {
          Spacer()
          Button("Start Timer") {
            model.startStreamTimer(minutes: timerMinutes, action: timerAction)
            showingTimerPopover = false
          }
          .buttonStyle(.borderedProminent)
          .controlSize(.small)
        }
      }
    }
    .padding(14)
    .frame(width: 280)
  }
}
