import AppKit
import HostKit
import SwiftUI

/// The menu bar icon. It also hands SwiftUI's window actions to the app delegate, since it is the
/// one view that exists from launch.
public struct MenuBarLabel: View {
  let model: AppModel
  let opener: WindowOpener
  @Environment(\.openWindow) private var openWindow
  @Environment(\.openSettings) private var openSettings

  public init(model: AppModel, opener: WindowOpener) {
    self.model = model
    self.opener = opener
  }

  public var body: some View {
    Image(nsImage: MenuBarIcon.image(for: model.summary.tone))
      .renderingMode(.template)
      .accessibilityLabel(Text(verbatim: model.summary.title))
      .onAppear {
        opener.install(openMain: { openWindow(id: MainWindowID.value) }, openSettings: { openSettings() })
      }
  }
}

/// The main window's scene identifier.
public enum MainWindowID {
  public static let value = "main"
}

/// The panel under the menu bar icon: service switch with safe inline stop confirmation during
/// active streams, active/paused stream module, two genuinely high-frequency quick tiles (Copy LAN
/// Address & Pair Device), and concise menu actions.
public struct MenuBarPanel: View {
  let model: AppModel
  let opener: WindowOpener
  @Environment(\.dismiss) private var dismiss
  @State private var confirmingStop = false
  @State private var copiedLAN = false
  @State private var selectedStreamID: String?

  public init(model: AppModel, opener: WindowOpener) {
    self.model = model
    self.opener = opener
  }

  private func activeStream(in streams: [ActiveSession]) -> ActiveSession? {
    if let selectedStreamID, let match = streams.first(where: { $0.id == selectedStreamID }) {
      return match
    }
    return streams.first
  }

  public var body: some View {
    let summary = model.summary
    VStack(alignment: .leading, spacing: 10) {
      HStack(spacing: 10) {
        VStack(alignment: .leading, spacing: 1) {
          Text(verbatim: "Sunshine Enhanced")
            .font(.headline)
          HStack(spacing: 5) {
            StatusDot(tone: summary.tone, size: 6)
            Text(verbatim: summary.short)
          }
          .font(.subheadline)
          .foregroundStyle(.secondary)
        }
        Spacer()
        if model.canControlService {
          Toggle("Service", isOn: Binding(
            get: { model.phase.isOn },
            set: { turnOn in
              if turnOn {
                confirmingStop = false
                model.startService()
              } else if !model.streams.isEmpty || model.isPausedSession {
                // Inline confirmation prevents accidental mid-stream disconnect without closing the popover.
                withAnimation(.easeInOut(duration: 0.15)) { confirmingStop = true }
              } else {
                model.stopService()
              }
            }))
            .toggleStyle(.switch)
            .labelsHidden()
            .disabled(model.phase.isBusy)
        }
      }
      .padding(.horizontal, 4)

      MaxHeightLayout(maxHeight: 440) {
        ViewThatFits(in: .vertical) {
          panelBody(summary: summary)
          ScrollView {
            panelBody(summary: summary)
              .padding(.trailing, 2)
          }
          .scrollIndicators(.automatic)
        }
      }

      Divider()
        .padding(.horizontal, 6)

      VStack(spacing: 1) {
        MenuRow("Open Main Window", symbol: "house") {
          dismiss()
          opener.open(.main)
        }
        MenuRow("Settings…", symbol: "gearshape", shortcut: "⌘,", key: ",") {
          dismiss()
          opener.open(.settings)
        }
        if model.canControlService {
          MenuRow("Restart Service", symbol: "arrow.clockwise") {
            dismiss()
            model.restartService()
          }
          .disabled(model.phase != .running)
        }
      }

      Divider()
        .padding(.horizontal, 6)

      MenuRow("Quit", symbol: nil, shortcut: "⌘Q", key: "q") {
        MainRunLoop.terminate()
      }
    }
    .padding(12)
    .frame(width: 336)
    .modifier(NoticeAlert(model: model))
    .onAppear { model.surfaceAppeared() }
    .onDisappear {
      confirmingStop = false
      model.surfaceDisappeared()
    }
  }

  @ViewBuilder
  private func panelBody(summary: StatusSummary) -> some View {
    VStack(alignment: .leading, spacing: 10) {
      if confirmingStop {
        HStack(spacing: 8) {
          Text("Stop service and end stream?")
            .font(.caption.weight(.medium))
            .fixedSize(horizontal: false, vertical: true)
          Spacer(minLength: 4)
          Button("Cancel") {
            confirmingStop = false
          }
          .controlSize(.small)
          Button("Stop", role: .destructive) {
            confirmingStop = false
            model.stopService()
          }
          .buttonStyle(.borderedProminent)
          .tint(.red)
          .controlSize(.small)
        }
        .padding(10)
        .panelCard(tint: .red)
      }

      if model.pairingRequested {
        PairingRequestBanner(model: model, opener: opener)
          .padding(10)
          .panelCard()
      }

      if let focusedStream = activeStream(in: model.streams) {
        let multiStream = model.streams.count > 1
        ForEach(model.streams) { stream in
          StreamModule(
            model: model,
            stream: stream,
            isSelected: multiStream && stream.id == focusedStream.id,
            onSelect: multiStream ? { selectedStreamID = stream.id } : nil
          )
        }
        LiveTuningModule(
          model: model,
          streams: model.streams,
          stream: focusedStream,
          selectedStreamID: $selectedStreamID
        )
        if model.streamTimerEndsAt != nil {
          let mins = model.streamTimerRemainingSeconds / 60
          let secs = model.streamTimerRemainingSeconds % 60
          HStack(spacing: 8) {
            Image(systemName: "timer")
              .foregroundStyle(.tint)
            Text("Stream Timer")
              .font(.caption.weight(.medium))
            Text(verbatim: String(format: "%02d:%02d", mins, secs))
              .font(.caption.weight(.semibold))
              .monospacedDigit()
              .foregroundStyle(.secondary)
            Spacer(minLength: 4)
            Button("Cancel") {
              model.cancelStreamTimer()
            }
            .controlSize(.small)
          }
          .padding(.horizontal, 10)
          .padding(.vertical, 7)
          .panelCard(cornerRadius: 10)
        }
      } else if model.isPausedSession {
        PausedModule(model: model)
      } else {
        Group {
          if model.phase == .running {
            Text("No stream in progress")
          } else {
            Text(verbatim: summary.detail)
          }
        }
        .font(.callout)
        .foregroundStyle(.secondary)
        .multilineTextAlignment(.center)
        .frame(maxWidth: .infinity)
        .padding(.vertical, 14)
        .padding(.horizontal, 10)
        .panelCard()
      }

      HStack(spacing: 10) {
        QuickActionTile(
          title: "LAN Address",
          subtitle: copiedLAN ? String(localized: "Copied") : (model.addresses.lanIPv4 ?? "–"),
          symbol: copiedLAN ? "checkmark" : "wifi",
          accented: model.addresses.lanIPv4 != nil
        ) {
          guard let lan = model.addresses.lanIPv4 else { return }
          copyToPasteboard(lan)
          copiedLAN = true
          Task {
            try? await Task.sleep(for: .seconds(1.4))
            copiedLAN = false
          }
        }
        .disabled(model.addresses.lanIPv4 == nil)

        QuickActionTile(
          title: "Pair Device",
          subtitle: String(localized: "Enter 4-digit PIN"),
          symbol: "plus",
          accented: false
        ) {
          dismiss()
          model.openPairingFlow(using: opener)
        }
        .disabled(model.phase != .running)
      }

      if model.restartNeeded {
        HStack(spacing: 10) {
          Text("Restart the service for network changes to take effect. Streams in progress end.")
            .font(.caption)
            .fixedSize(horizontal: false, vertical: true)
          Spacer(minLength: 4)
          Button("Restart") {
            model.restartService()
          }
          .controlSize(.small)
        }
        .padding(10)
        .panelCard(tint: .orange)
      }
    }
  }
}

/// A stream in progress, with full-width live rate + duration row and Disconnect button.
private struct StreamModule: View {
  let model: AppModel
  let stream: ActiveSession
  var isSelected: Bool = false
  var onSelect: (() -> Void)? = nil
  @State private var disconnecting = false
  @Environment(\.colorScheme) private var colorScheme

  var body: some View {
    let fpsText = "\(Int(stream.actualFps.rounded())) fps"
    let mbpsText = String(format: "%.1f Mbps", stream.actualBitrateKbps / 1000.0)

    VStack(alignment: .leading, spacing: 6) {
      HStack(spacing: 8) {
        Image(systemName: Formatting.deviceSymbol(for: stream.clientName))
          .font(.system(size: 13, weight: .medium))
          .foregroundStyle(.white)
          .frame(width: 28, height: 28)
          .background(Color.accentColor, in: .circle)
          .accessibilityHidden(true)

        HStack(spacing: 5) {
          Text(verbatim: stream.clientName.isEmpty ? stream.appName : stream.clientName)
            .fontWeight(.semibold)
            .lineLimit(1)
          if let pathLabel = Formatting.connectionPath(stream.connectionPath) {
            Text(verbatim: pathLabel)
              .font(.caption2.weight(.medium))
              .foregroundStyle(.secondary)
              .padding(.horizontal, 5)
              .padding(.vertical, 1)
              .background(Color.primary.opacity(colorScheme == .dark ? 0.12 : 0.08), in: .capsule)
              .lineLimit(1)
              .fixedSize()
          }
          if stream.micActive {
            Image(systemName: "mic.fill")
              .font(.caption2)
              .foregroundStyle(.green)
              .help("Mic Active")
              .accessibilityLabel(Text("Mic Active"))
          }
        }

        Spacer(minLength: 4)

        Button("Disconnect") {
          disconnecting = true
          Task {
            await model.disconnect(stream)
            disconnecting = false
          }
        }
        .controlSize(.small)
        .disabled(disconnecting)
      }

      HStack(spacing: 6) {
        Text(verbatim: "\(fpsText) · \(mbpsText)")
          .monospacedDigit()
          .lineLimit(1)
        Spacer(minLength: 6)
        Text(verbatim: Formatting.duration(stream.uptimeSeconds))
          .monospacedDigit()
          .lineLimit(1)
      }
      .font(.caption)
      .foregroundStyle(.secondary)
      .padding(.leading, 36)
    }
    .padding(10)
    .panelCard(highlighted: isSelected)
    .onTapGesture {
      onSelect?()
    }
  }
}

/// Live in-stream tuning module in the menu bar panel: per-stream target bitrate (up to 500 Mbps /
/// max ceiling), instant IDR refresh, and virtual display UI scale, clearly separated from
/// host-wide FEC protection and adaptive pacing.
private struct LiveTuningModule: View {
  let model: AppModel
  let streams: [ActiveSession]
  let stream: ActiveSession
  @Binding var selectedStreamID: String?

  @State private var bitrateDraftMbps: Double = 40
  @State private var editingBitrate = false
  @State private var applyingBitrate = false
  @State private var idrSent = false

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
    let cfg = model.config ?? ServiceConfig()
    let configDisabled = model.phase != .running || model.config == nil
    let currentScale = model.currentLiveScale(for: stream)
    let currentFec = cfg.fecPercentage

    VStack(alignment: .leading, spacing: 8) {
      if streams.count > 1 {
        HStack(spacing: 8) {
          Text("Live Tuning")
            .font(.caption.weight(.semibold))
            .foregroundStyle(.secondary)
          Spacer(minLength: 4)
          Picker("Active Stream", selection: Binding(
            get: { stream.id },
            set: { selectedStreamID = $0 }
          )) {
            ForEach(streams) { item in
              Text(verbatim: item.clientName.isEmpty ? item.appName : item.clientName).tag(item.id)
            }
          }
          .labelsHidden()
          .controlSize(.small)
          .fixedSize()
        }
      }

      VStack(alignment: .leading, spacing: 4) {
        HStack(spacing: 6) {
          Text("Target Bitrate")
            .font(.caption.weight(.medium))
            .foregroundStyle(.secondary)
          Spacer(minLength: 4)
          HStack(spacing: 2) {
            Text(verbatim: "\(Int(activeBitrateMbps))")
              .font(.caption.weight(.semibold))
              .monospacedDigit()
            Text(verbatim: "/ \(Int(maxBitrateMbps)) Mbps")
              .font(.caption)
              .foregroundStyle(.secondary)
              .monospacedDigit()
          }
          .help(model.config?.maxBitrateKbps == 0
                ? String(localized: "Slider defaults to 50 Mbps when Max Bitrate is Unlimited. Raise Max Bitrate in Display settings for higher values.")
                : String(localized: "Upper limit follows Max Bitrate in Display settings."))
          Button {
            Task {
              if await model.requestKeyframe() {
                idrSent = true
                try? await Task.sleep(for: .seconds(1.4))
                idrSent = false
              }
            }
          } label: {
            Image(systemName: idrSent ? "checkmark" : "arrow.clockwise")
              .font(.system(size: 11, weight: .medium))
              .foregroundStyle(idrSent ? Color.green : Color.secondary)
          }
          .buttonStyle(.borderless)
          .help(idrSent ? String(localized: "Frame Refreshed") : String(localized: "Refresh Frame"))
        }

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
        .controlSize(.small)
        .disabled(applyingBitrate)
      }

      HStack(spacing: 8) {
        Text("UI Scale")
          .font(.caption)
          .foregroundStyle(.secondary)
        Spacer(minLength: 4)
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
        .disabled(configDisabled)
      }

      Divider()
        .opacity(0.6)

      if streams.count > 1 {
        Text("All Streams")
          .font(.caption2.weight(.medium))
          .foregroundStyle(.tertiary)
      }

      HStack(spacing: 8) {
        Text("FEC Packet Protection")
          .font(.caption)
          .foregroundStyle(.secondary)
        Spacer(minLength: 4)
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
        .disabled(configDisabled)
      }

      HStack(spacing: 8) {
        Text("Adaptive Packet Pacing")
          .font(.caption)
          .foregroundStyle(.secondary)
        Spacer(minLength: 4)
        Toggle("Adaptive Packet Pacing", isOn: Binding(
          get: { cfg.hostAdaptivePacing },
          set: { val in Task { await model.setHostAdaptivePacing(val) } }
        ))
        .toggleStyle(.switch)
        .controlSize(.mini)
        .labelsHidden()
        .disabled(configDisabled)
      }
    }
    .padding(10)
    .panelCard()
    .onChange(of: stream.id) { _, _ in
      editingBitrate = false
    }
  }
}

/// A paused session holding a virtual display open.
private struct PausedModule: View {
  let model: AppModel
  @State private var ending = false

  var body: some View {
    HStack(spacing: 10) {
      Image(systemName: "pause.fill")
        .font(.system(size: 13, weight: .semibold))
        .foregroundStyle(.orange)
        .frame(width: 32, height: 32)
        .background(Color.orange.opacity(0.16), in: .circle)
      VStack(alignment: .leading, spacing: 1) {
        Text("Session paused")
          .fontWeight(.semibold)
        Text(verbatim: model.sessionStatus.appName.isEmpty ? "Desktop" : model.sessionStatus.appName)
          .font(.caption)
          .foregroundStyle(.secondary)
      }
      Spacer(minLength: 6)
      Button("Stop") {
        ending = true
        Task {
          await model.endPausedSession()
          ending = false
        }
      }
      .controlSize(.small)
      .disabled(ending)
    }
    .padding(10)
    .panelCard()
  }
}

/// A Control Center style instant action tile.
private struct QuickActionTile: View {
  let title: LocalizedStringKey
  let subtitle: String
  let symbol: String
  let accented: Bool
  let action: () -> Void
  @Environment(\.isEnabled) private var isEnabled
  @Environment(\.colorScheme) private var colorScheme

  var body: some View {
    Button(action: action) {
      HStack(spacing: 8) {
        Image(systemName: symbol)
          .font(.system(size: 12.5, weight: .semibold))
          .foregroundStyle(accented ? Color.white : Color.primary)
          .frame(width: 28, height: 28)
          .background(
            accented
              ? AnyShapeStyle(Color.accentColor)
              : AnyShapeStyle(Color.primary.opacity(colorScheme == .dark ? 0.12 : 0.08)),
            in: .circle
          )
        VStack(alignment: .leading, spacing: 1) {
          Text(title)
            .font(.caption.weight(.semibold))
            .lineLimit(1)
          Text(verbatim: subtitle)
            .font(.caption2)
            .foregroundStyle(.secondary)
            .lineLimit(1)
            .truncationMode(.middle)
        }
        Spacer(minLength: 0)
      }
      .padding(8)
      .frame(maxWidth: .infinity)
      .panelCard()
      .opacity(isEnabled ? 1 : 0.45)
    }
    .buttonStyle(.plain)
  }
}

/// A menu-like row that highlights under the pointer and optionally binds a real keyboard shortcut.
private struct MenuRow: View {
  let title: LocalizedStringKey
  let symbol: String?
  let shortcut: String?
  let key: KeyEquivalent?
  let action: () -> Void
  @State private var hovering = false
  @Environment(\.isEnabled) private var isEnabled

  init(_ title: LocalizedStringKey, symbol: String? = nil, shortcut: String? = nil,
       key: KeyEquivalent? = nil, action: @escaping () -> Void) {
    self.title = title
    self.symbol = symbol
    self.shortcut = shortcut
    self.key = key
    self.action = action
  }

  private var rowButton: some View {
    Button(action: action) {
      HStack(spacing: 8) {
        if let symbol {
          Image(systemName: symbol)
            .font(.system(size: 12))
            .frame(width: 14)
            .foregroundStyle(hovering && isEnabled ? AnyShapeStyle(.white.opacity(0.9)) : AnyShapeStyle(.secondary))
        }
        Text(title)
        Spacer()
        if let shortcut {
          Text(verbatim: shortcut)
            .foregroundStyle(hovering && isEnabled ? AnyShapeStyle(.white.opacity(0.8)) : AnyShapeStyle(.secondary))
        }
      }
      .padding(.horizontal, 8)
      .padding(.vertical, 5)
      .foregroundStyle(hovering && isEnabled ? AnyShapeStyle(.white) : AnyShapeStyle(.primary))
      .background(hovering && isEnabled ? AnyShapeStyle(Color.accentColor) : AnyShapeStyle(.clear),
                  in: RoundedRectangle(cornerRadius: 8, style: .continuous))
      .contentShape(.rect)
      .opacity(isEnabled ? 1 : 0.4)
    }
    .buttonStyle(.plain)
    .onHover { hovering = $0 }
  }

  var body: some View {
    if let key {
      rowButton.keyboardShortcut(key, modifiers: .command)
    } else {
      rowButton
    }
  }
}

/// Crisp Control Center-style elevated card surface for menu bar popover modules. Uses bright
/// translucent fills in Light Mode so cards never turn muddy gray over dark windows behind glass.
private struct PanelCardModifier: ViewModifier {
  var cornerRadius: CGFloat = 12
  var tint: Color? = nil
  var highlighted: Bool = false
  @Environment(\.colorScheme) private var colorScheme

  func body(content: Content) -> some View {
    let shape = RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
    let baseFill: Color = colorScheme == .dark
      ? Color.white.opacity(0.08)
      : Color.white.opacity(0.58)
    let borderColor: Color = {
      if highlighted { return Color.accentColor.opacity(0.75) }
      if let tint { return tint.opacity(colorScheme == .dark ? 0.35 : 0.25) }
      return colorScheme == .dark ? Color.white.opacity(0.10) : Color.black.opacity(0.06)
    }()

    content
      .background {
        ZStack {
          shape.fill(baseFill)
          if let tint {
            shape.fill(tint.opacity(colorScheme == .dark ? 0.16 : 0.12))
          }
        }
      }
      .overlay(
        shape.strokeBorder(borderColor, lineWidth: highlighted ? 1.5 : 0.5)
      )
      .contentShape(shape)
  }
}

private extension View {
  func panelCard(cornerRadius: CGFloat = 12, tint: Color? = nil, highlighted: Bool = false) -> some View {
    modifier(PanelCardModifier(cornerRadius: cornerRadius, tint: tint, highlighted: highlighted))
  }
}

/// Measures its child at `maxHeight` regardless of minimum/zero probes (such as `MenuBarExtra`
/// popover sizing) and hugs the child's returned height up to `maxHeight` without stretching.
private struct MaxHeightLayout: Layout {
  let maxHeight: CGFloat

  func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
    guard let child = subviews.first else { return .zero }
    let size = child.sizeThatFits(ProposedViewSize(width: proposal.width, height: maxHeight))
    return CGSize(width: size.width, height: ceil(min(size.height, maxHeight)))
  }

  func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
    guard let child = subviews.first else { return }
    child.place(at: bounds.origin, proposal: ProposedViewSize(width: bounds.width, height: bounds.height))
  }
}
