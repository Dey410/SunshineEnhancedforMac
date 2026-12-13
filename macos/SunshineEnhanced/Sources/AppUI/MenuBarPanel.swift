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

/// The panel under the menu bar icon. Between streams: the devices that can connect and the
/// switches people change. During one: its rates and controls. Then the way to the windows.
public struct MenuBarPanel: View {
  let model: AppModel
  let opener: WindowOpener
  @Environment(\.dismiss) private var dismiss
  @State private var confirmingStop = false
  @State private var selectedStreamID: String?

  public init(model: AppModel, opener: WindowOpener) {
    self.model = model
    self.opener = opener
  }

  /// The stream whose controls are shown.
  private var focusedStreamID: String? {
    model.streams.contains { $0.id == selectedStreamID } ? selectedStreamID : model.streams.first?.id
  }

  public var body: some View {
    VStack(alignment: .leading, spacing: 10) {
      header

      MaxHeightLayout(maxHeight: 440) {
        ViewThatFits(in: .vertical) {
          panelBody
          ScrollView {
            panelBody
              .padding(.trailing, 2)
          }
          .scrollIndicators(.automatic)
        }
      }

      Divider()
        .padding(.horizontal, 6)

      VStack(spacing: 1) {
        MenuRow("Open Main Window", symbol: "macwindow") {
          dismiss()
          opener.open(.main)
        }
        MenuRow("Settings…", symbol: "gearshape", shortcut: "⌘,", key: ",") {
          dismiss()
          opener.open(.settings)
        }
        MenuRow("Quit", symbol: "power", shortcut: "⌘Q", key: "q") {
          MainRunLoop.terminate()
        }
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

  private var header: some View {
    let status = model.readiness
    return HStack(spacing: 10) {
      VStack(alignment: .leading, spacing: 2) {
        Text(verbatim: "Sunshine Enhanced")
          .font(.headline)
        HStack(spacing: 5) {
          StatusDot(tone: status.tone, size: 7)
          Text(verbatim: status.text)
            .fontWeight(.medium)
            .foregroundStyle(status.tone == .stopped ? Color.secondary : status.tone.color)
            .lineLimit(1)
          // Where nothing can connect, the address is no use.
          if [.running, .streaming, .paused].contains(status.tone), let lan = model.addresses.lanIPv4 {
            CopyableAddress(address: lan)
              .padding(.leading, 3)
          }
        }
        .font(.subheadline)
      }
      Spacer(minLength: 0)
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
  }

  private var panelBody: some View {
    VStack(alignment: .leading, spacing: 10) {
      notices

      if !model.streams.isEmpty {
        ForEach(model.streams) { stream in
          StreamCard(model: model, opener: opener, stream: stream, expanded: stream.id == focusedStreamID) {
            withAnimation(.easeInOut(duration: 0.15)) { selectedStreamID = stream.id }
          }
        }
        if model.streamTimerEndsAt != nil {
          timer
        }
      } else if model.phase != .running {
        notRunning
      } else {
        if model.isPausedSession {
          PausedModule(model: model)
        } else if model.hostLoaded {
          PanelDevices(model: model, opener: opener)
        } else {
          Group {
            if model.hostRefreshFailed {
              Text("Host status unavailable")
                .font(.callout)
                .foregroundStyle(.secondary)
            } else {
              ProgressView().controlSize(.small)
            }
          }
          .frame(maxWidth: .infinity, minHeight: 88)
          .panelCard()
        }
        PanelSwitches(model: model)
      }
    }
  }

  @ViewBuilder private var notices: some View {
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

    if model.restartNeeded {
      HStack(spacing: 10) {
        Text("Restart the service for network changes to take effect. Streams in progress end.")
          .font(.caption)
          .fixedSize(horizontal: false, vertical: true)
        Spacer(minLength: 4)
        Button("Restart") {
          model.requestServiceRestart()
        }
        .controlSize(.small)
      }
      .padding(10)
      .panelCard(tint: .orange)
    }

    // Home lists them with the buttons that fix them.
    let attention = AttentionItem.all(in: model) { _ in }
    if !attention.isEmpty {
      Button {
        dismiss()
        model.selectedPage = .home
        opener.open(.main)
      } label: {
        HStack(spacing: 10) {
          Image(systemName: "exclamationmark.triangle.fill")
            .foregroundStyle(.orange)
            .accessibilityHidden(true)
          VStack(alignment: .leading, spacing: 1) {
            Text("\(attention.count) items need attention")
              .font(.callout.weight(.medium))
            Text(verbatim: attention.map(\.title).joined(separator: " · "))
              .font(.caption)
              .foregroundStyle(.secondary)
          }
          .lineLimit(1)
          Spacer(minLength: 4)
          Image(systemName: "chevron.right")
            .font(.caption2.weight(.semibold))
            .foregroundStyle(.tertiary)
            .accessibilityHidden(true)
        }
        .padding(10)
      }
      .buttonStyle(HoverHighlightButtonStyle(cornerRadius: 12))
      .panelCard(tint: .orange)
    }
  }

  private var timer: some View {
    HStack(spacing: 8) {
      Image(systemName: "timer")
        .foregroundStyle(.tint)
      Text("Stream Timer")
        .font(.caption.weight(.medium))
      Text(verbatim: String(format: "%02d:%02d", model.streamTimerRemainingSeconds / 60,
                            model.streamTimerRemainingSeconds % 60))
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

  private var notRunning: some View {
    VStack(spacing: 10) {
      Text(verbatim: model.summary.detail)
        .font(.callout)
        .foregroundStyle(.secondary)
        .multilineTextAlignment(.center)
        .fixedSize(horizontal: false, vertical: true)
      if case .failed = model.phase {
        Button("Open Logs") {
          dismiss()
          model.openDiagnostics(.logs)
          opener.open(.main)
        }
        .controlSize(.small)
      }
    }
    .frame(maxWidth: .infinity)
    .padding(.vertical, 16)
    .padding(.horizontal, 12)
    .panelCard()
  }
}

/// This Mac's address in the status line; a click copies it.
private struct CopyableAddress: View {
  let address: String
  @State private var copied = false

  var body: some View {
    Button {
      copyToPasteboard(address)
      copied = true
      Task {
        try? await Task.sleep(for: .seconds(1.4))
        copied = false
      }
    } label: {
      HStack(spacing: 3) {
        Text(verbatim: address)
          .monospacedDigit()
        Image(systemName: copied ? "checkmark" : "doc.on.doc")
          .font(.system(size: 9, weight: .semibold))
          .foregroundStyle(copied ? AnyShapeStyle(.green) : AnyShapeStyle(.secondary))
          .frame(width: 12)
      }
      .foregroundStyle(.secondary)
      .fixedSize()
      .contentShape(.rect)
    }
    .buttonStyle(.plain)
    .help(copied ? String(localized: "Copied") : String(localized: "Copy"))
    .accessibilityLabel(Text("LAN Address"))
    .accessibilityValue(Text(verbatim: address))
  }
}

/// The paired devices seen last, each opening its page.
struct PanelDevices: View {
  let model: AppModel
  let opener: WindowOpener
  @Environment(\.dismiss) private var dismiss

  static let limit = 3

  static func shown(of clients: [PairedClient]) -> [PairedClient] {
    Array(clients.sorted { ($0.lastSeen ?? .distantPast) > ($1.lastSeen ?? .distantPast) }.prefix(limit))
  }

  var body: some View {
    if model.clients.isEmpty {
      VStack(spacing: 4) {
        Text("No paired devices yet")
          .font(.callout.weight(.semibold))
        Text("Pair an iPad or Moonlight client to stream your Mac.")
          .font(.caption)
          .foregroundStyle(.secondary)
          .multilineTextAlignment(.center)
          .fixedSize(horizontal: false, vertical: true)
        Button("Pair Device…", action: pair)
          .buttonStyle(.borderedProminent)
          .controlSize(.small)
          .padding(.top, 6)
      }
      .padding(14)
      .frame(maxWidth: .infinity)
      .panelCard()
    } else {
      VStack(spacing: 2) {
        HStack(spacing: 10) {
          Text("Paired Devices")
            .font(.caption.weight(.semibold))
            .foregroundStyle(.secondary)
          Spacer()
          if model.clients.count > Self.limit {
            Button("View All") {
              dismiss()
              model.selectedPage = .devices
              opener.open(.main)
            }
            .buttonStyle(.link)
            .font(.caption)
          }
          Button(action: pair) {
            Image(systemName: "plus")
              .font(.system(size: 11, weight: .semibold))
              .foregroundStyle(.secondary)
              .frame(width: 20, height: 20)
          }
          .buttonStyle(HoverHighlightButtonStyle(cornerRadius: 6))
          .help("Pair Device…")
          .accessibilityLabel(Text("Pair Device…"))
        }
        .padding(.leading, 8)
        .padding(.trailing, 2)

        ForEach(Self.shown(of: model.clients)) { client in
          Button {
            dismiss()
            model.showDevice(id: client.id)
            opener.open(.main)
          } label: {
            DeviceRow(client: client, showsChevron: true)
          }
          .buttonStyle(HoverHighlightButtonStyle(cornerRadius: 8))
        }
      }
      .padding(5)
      .panelCard()
    }
  }

  private func pair() {
    dismiss()
    model.openPairingFlow(using: opener)
  }
}

/// Home's quick controls in the space of the panel.
private struct PanelSwitches: View {
  let model: AppModel

  var body: some View {
    HStack(alignment: .top, spacing: 0) {
      ForEach(QuickSwitch.allCases) { item in
        let isOn = item.isOn(in: model)
        Toggle(isOn: isOn) {
          VStack(spacing: 5) {
            QuickSwitchIcon(item: item, isOn: isOn.wrappedValue)
            Text(verbatim: item.title)
              .font(.caption)
              .lineLimit(1)
              .minimumScaleFactor(0.8)
          }
        }
        .toggleStyle(IconToggleStyle())
        .disabled(item.isDisabled(in: model))
        .help(item.problem(in: model) ?? item.help)
      }
    }
    .padding(5)
    .panelCard()
  }
}

/// A toggle whose icon alone shows whether it is on, as in Control Center.
private struct IconToggleStyle: ToggleStyle {
  func makeBody(configuration: Configuration) -> some View {
    Button {
      configuration.isOn.toggle()
    } label: {
      configuration.label
        .padding(.horizontal, 4)
        .padding(.vertical, 7)
        .frame(maxWidth: .infinity)
    }
    .buttonStyle(HoverHighlightButtonStyle(cornerRadius: 8))
    .accessibilityRepresentation {
      Toggle(isOn: configuration.$isOn) { configuration.label }
    }
  }
}

/// A stream in progress: who it goes to and, when expanded, its rates and controls. With several,
/// one is expanded, and a click on another expands that one instead.
private struct StreamCard: View {
  let model: AppModel
  let opener: WindowOpener
  let stream: ActiveSession
  let expanded: Bool
  let onExpand: () -> Void
  @State private var disconnecting = false

  private var fps: String { "\(Int(stream.actualFps.rounded()))" }
  private var mbps: String { String(format: "%.1f", stream.actualBitrateKbps / 1000) }

  private var details: String {
    var parts = [Formatting.connectionPath(stream.connectionPath)]
    if expanded {
      parts.append(Formatting.duration(stream.uptimeSeconds))
    } else {
      parts += ["\(fps) fps", "\(mbps) Mbps"]
    }
    return parts.compactMap { $0 }.joined(separator: " · ")
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 10) {
      HStack(spacing: 10) {
        Image(systemName: Formatting.deviceSymbol(for: stream.clientName))
          .font(.system(size: 13, weight: .medium))
          .foregroundStyle(.white)
          .frame(width: 30, height: 30)
          .background(Color.accentColor, in: .circle)
          .accessibilityHidden(true)

        VStack(alignment: .leading, spacing: 1) {
          HStack(spacing: 5) {
            Text(verbatim: stream.clientName.isEmpty ? stream.appName : stream.clientName)
              .fontWeight(.semibold)
            if stream.micActive {
              Image(systemName: "mic.fill")
                .font(.caption2)
                .foregroundStyle(.green)
                .help("Mic Active")
                .accessibilityLabel(Text("Mic Active"))
            }
          }
          Text(verbatim: details)
            .font(.caption)
            .monospacedDigit()
            .foregroundStyle(.secondary)
        }
        .lineLimit(1)

        Spacer(minLength: 4)

        Button("Disconnect") {
          disconnecting = true
          Task {
            await model.disconnect(stream)
            disconnecting = false
          }
        }
        .controlSize(.small)
        .fixedSize()
        .disabled(disconnecting)
      }
      .contentShape(.rect)
      .onTapGesture(perform: onExpand)
      .accessibilityAction(.default, onExpand)

      if expanded {
        HStack(spacing: 0) {
          rate("Frame Rate", fps, "fps")
          Divider()
          rate("Bitrate", mbps, "Mbps")
          Divider()
          rate("Host Latency", stream.encodeLatencyMs > 0 ? String(format: "%.1f", stream.encodeLatencyMs) : "–", "ms")
        }
        .fixedSize(horizontal: false, vertical: true)

        if model.health(of: stream).isUnstable {
          Button {
            model.openDiagnostics(.doctor)
            opener.open(.main)
          } label: {
            HStack(spacing: 6) {
              Label(ConnectionHealth.title(path: stream.connectionPath), systemImage: "exclamationmark.triangle.fill")
                .fontWeight(.medium)
                .foregroundStyle(.orange)
              Spacer(minLength: 4)
              Image(systemName: "chevron.right").foregroundStyle(.tertiary)
            }
            .font(.caption)
            .padding(.horizontal, 8)
            .padding(.vertical, 6)
          }
          .buttonStyle(HoverHighlightButtonStyle(cornerRadius: 6))
          .background(Color.orange.opacity(0.12), in: .rect(cornerRadius: 6))
          .help("Find out where the connection breaks")
        }

        Divider()
        StreamTuning(model: model, stream: stream)
      }
    }
    .padding(10)
    .panelCard()
  }

  private func rate(_ title: LocalizedStringKey, _ value: String, _ unit: String) -> some View {
    VStack(spacing: 1) {
      HStack(alignment: .firstTextBaseline, spacing: 3) {
        Text(verbatim: value)
          .font(.title3.weight(.semibold))
          .monospacedDigit()
        Text(verbatim: unit)
          .font(.caption)
          .foregroundStyle(.secondary)
      }
      Text(title)
        .font(.caption)
        .foregroundStyle(.secondary)
    }
    .lineLimit(1)
    .frame(maxWidth: .infinity)
    .accessibilityElement(children: .combine)
  }
}

/// What can change during a stream: its target bitrate, a fresh frame and its UI scale, then the
/// packet protection and pacing that every stream shares.
private struct StreamTuning: View {
  let model: AppModel
  let stream: ActiveSession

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

      DisclosureGroup {
        VStack(alignment: .leading, spacing: 8) {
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

          Text("All Streams")
            .font(.caption2.weight(.medium))
            .foregroundStyle(.secondary)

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
        }.padding(.top, 6)
      } label: {
        Text("Live Tuning").font(.caption.weight(.medium)).foregroundStyle(.secondary)
      }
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
  @Environment(\.colorScheme) private var colorScheme

  func body(content: Content) -> some View {
    let shape = RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
    let baseFill: Color = colorScheme == .dark
      ? Color.white.opacity(0.08)
      : Color.white.opacity(0.58)
    let borderColor: Color = {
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
        shape.strokeBorder(borderColor, lineWidth: 0.5)
      )
      .contentShape(shape)
  }
}

private extension View {
  func panelCard(cornerRadius: CGFloat = 12, tint: Color? = nil) -> some View {
    modifier(PanelCardModifier(cornerRadius: cornerRadius, tint: tint))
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
