import AppKit
import HostKit
import SwiftUI

/// Home: compact host status & copyable addresses, live stream telemetry or ready/paused hero,
/// progressive system permissions, and recent streams.
public struct HomeView: View {
  let model: AppModel
  let loginItem: LoginItem?
  @Environment(\.openSettings) private var openSettings
  @State private var confirmingStop = false
  @State private var selectedStreamID: String?
  @State private var inspectedSession: SessionSummary?

  public init(model: AppModel, loginItem: LoginItem? = nil) {
    self.model = model
    self.loginItem = loginItem
  }

  public var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 16) {
        if let loginItem, loginItem.refusedByLaunchd {
          SurfaceCard(padding: 12) {
            LoginItemRefusedBanner(loginItem: loginItem)
          }
        }
        if model.pairingRequested {
          SurfaceCard(padding: 12) {
            PairingRequestBanner(model: model)
          }
        }
        if model.restartNeeded {
          SurfaceCard(padding: 12) {
            HStack(spacing: 12) {
              Image(systemName: "exclamationmark.triangle.fill")
                .font(.title3)
                .foregroundStyle(.orange)
                .accessibilityHidden(true)
              Text("Restart the service for network changes to take effect. Streams in progress end.")
                .font(.callout)
                .fixedSize(horizontal: false, vertical: true)
              Spacer(minLength: 8)
              if model.canControlService {
                Button("Restart Service") {
                  model.restartService()
                }
                .buttonStyle(.borderedProminent)
                .controlSize(.small)
              }
            }
          }
        }
        if model.streamTimerExpiredNotice {
          SurfaceCard(padding: 12) {
            HStack(spacing: 12) {
              Image(systemName: "timer")
                .font(.title3)
                .foregroundStyle(.orange)
              VStack(alignment: .leading, spacing: 2) {
                Text("Stream timer finished")
                  .fontWeight(.semibold)
                Text(model.streamTimerAction == .disconnect
                     ? String(localized: "Active streams were disconnected automatically.")
                     : String(localized: "Your scheduled streaming time has elapsed."))
                  .font(.callout)
                  .foregroundStyle(.secondary)
              }
              Spacer()
              Button("Dismiss") {
                model.cancelStreamTimer()
              }
              .controlSize(.small)
            }
          }
        }

        HostHeaderBar(model: model, confirmingStop: $confirmingStop) {
          model.selectedSettingsTab = .network
          openSettings()
        }

        heroSection

        if !model.streams.isEmpty {
          PermissionStrip(model: model) {
            model.selectedSettingsTab = .privacy
            openSettings()
          }
        } else {
          HStack(alignment: .top, spacing: 16) {
            HostReadinessSection(
              model: model,
              openPrivacySettings: {
                model.selectedSettingsTab = .privacy
                openSettings()
              },
              openAudioSettings: {
                model.selectedSettingsTab = .audio
                openSettings()
              }
            )
            PairedDevicesSection(model: model)
          }
          .fixedSize(horizontal: false, vertical: true)
        }

        RecentStreamsSection(model: model) { session in
          inspectedSession = session
        }
      }
      .padding(.horizontal, 24)
      .padding(.vertical, 18)
    }
    .modifier(StopServiceConfirmation(isPresented: $confirmingStop, model: model))
    .sheet(item: $inspectedSession) { session in
      SessionDetailSheet(model: model, session: session)
    }
    .onReceive(NotificationCenter.default.publisher(for: NSApplication.didBecomeActiveNotification)) { _ in
      Task { await model.refreshPermissions() }
    }
  }

  private func selectedStream(in streams: [ActiveSession]) -> ActiveSession? {
    if let selectedStreamID, let match = streams.first(where: { $0.id == selectedStreamID }) {
      return match
    }
    return streams.first
  }

  @ViewBuilder private var heroSection: some View {
    let streams = model.streams
    if let stream = selectedStream(in: streams) {
      ActiveStreamHeroCard(model: model, streams: streams, stream: stream, selectedStreamID: $selectedStreamID)
    } else if model.isPausedSession {
      PausedSessionHeroCard(model: model)
    } else if model.phase == .running {
      IdleReadyHeroCard(model: model)
    } else {
      StoppedOrErrorHeroCard(model: model)
    }
  }
}

/// Compact host bar: Mac hardware icon, host name, unified status pill, subtle idle hardware
/// load summary, copyable LAN/IPv6 pills, and a compact service actions menu.
private struct HostHeaderBar: View {
  let model: AppModel
  @Binding var confirmingStop: Bool
  let openNetworkSettings: () -> Void
  private static let symbol = MacModel.symbol(forProductName: MacModel.productName())

  private var idleHostLoadSummary: String? {
    guard model.phase == .running, model.streams.isEmpty else { return nil }
    var parts: [String] = []
    if !model.hostInfo.cpuModel.isEmpty {
      parts.append(model.hostInfo.cpuModel)
    }
    if model.hostStats.cpuPercent >= 0 {
      parts.append("CPU \(Int(model.hostStats.cpuPercent.rounded()))%")
    }
    if model.hostStats.gpuPercent >= 0 {
      parts.append("GPU \(Int(model.hostStats.gpuPercent.rounded()))%")
    }
    if model.hostStats.ramPercent >= 0 {
      parts.append("RAM \(Int(model.hostStats.ramPercent.rounded()))%")
    }
    return parts.isEmpty ? nil : parts.joined(separator: " · ")
  }

  var body: some View {
    let summary = model.summary
    HStack(alignment: .center, spacing: 12) {
      Image(systemName: Self.symbol)
        .font(.system(size: 32, weight: .light))
        .foregroundStyle(.secondary)
        .frame(width: 42)
        .accessibilityHidden(true)

      VStack(alignment: .leading, spacing: 3) {
        HStack(spacing: 8) {
          Text(verbatim: model.hostName)
            .font(.title2.weight(.semibold))
            .lineLimit(1)
          HStack(spacing: 5) {
            StatusDot(tone: summary.tone, size: 7)
            Text(verbatim: summary.short)
              .font(.caption.weight(.medium))
          }
          .padding(.horizontal, 8)
          .padding(.vertical, 3)
          .background(summary.tone.color.opacity(0.14), in: .capsule)
          .foregroundStyle(summary.tone == .stopped ? Color.secondary : summary.tone.color)
        }
        Text(verbatim: summary.detail)
          .font(.callout)
          .foregroundStyle(.secondary)
          .lineLimit(2)
        if let load = idleHostLoadSummary {
          Text(verbatim: load)
            .font(.caption)
            .foregroundStyle(.tertiary)
            .monospacedDigit()
            .lineLimit(1)
            .truncationMode(.middle)
        }
      }

      Spacer(minLength: 10)

      HStack(spacing: 6) {
        if let lan = model.addresses.lanIPv4 {
          CopyableAddressPill(title: "LAN", address: lan)
        }
        if model.config?.ipv6Enabled == true, let global = model.addresses.globalIPv6 {
          CopyableAddressPill(title: "IPv6", address: global)
        } else if model.config != nil, model.config?.ipv6Enabled == false, model.addresses.globalIPv6 != nil {
          Button {
            openNetworkSettings()
          } label: {
            Text("IPv6 Off")
              .font(.caption)
              .foregroundStyle(.secondary)
              .padding(.horizontal, 8)
              .padding(.vertical, 5)
              .background(.quaternary.opacity(0.55), in: .capsule)
          }
          .buttonStyle(.plain)
          .help("IPv6 listening is disabled in Network settings.")
        }

        if model.canControlService, model.phase.isOn || model.phase == .stopping {
          serviceMenu
        }
      }
    }
  }

  private var serviceMenu: some View {
    Menu {
      Button {
        model.restartService()
      } label: {
        Label("Restart Service", systemImage: "arrow.clockwise")
      }
      .disabled(model.phase != .running)

      Divider()

      Button(role: .destructive) {
        confirmingStop = true
      } label: {
        Label("Stop Service…", systemImage: "stop.circle")
      }
      .disabled(model.phase.isBusy)
    } label: {
      Image(systemName: "ellipsis.circle")
        .font(.system(size: 16))
        .opacity(0.65)
        .padding(.horizontal, 4)
        .padding(.vertical, 3)
    }
    .menuStyle(.borderlessButton)
    .menuIndicator(.hidden)
    .fixedSize()
    .disabled(model.phase == .stopping)
    .help("Service Actions")
    .accessibilityLabel(Text("Service Actions"))
  }
}

/// Active stream hero: Arrangement diagram + tight 2×2 metric grid + dynamic Swift Charts telemetry.
private struct ActiveStreamHeroCard: View {
  let model: AppModel
  let streams: [ActiveSession]
  let stream: ActiveSession
  @Binding var selectedStreamID: String?
  @State private var disconnecting = false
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

  private var networkTileText: String {
    var parts: [String] = []
    if !stream.clientAddress.isEmpty {
      parts.append(stream.clientAddress)
    } else if let pathLabel = Formatting.connectionPath(stream.connectionPath) {
      parts.append(pathLabel)
    }
    if stream.clientReportedLosses > 0 {
      parts.append(String(localized: "\(stream.clientReportedLosses) loss"))
    } else if stream.frameIntervalJitterMs > 0 {
      let ms = String(format: "%.1f ms", stream.frameIntervalJitterMs)
      parts.append(String(localized: "\(ms) jitter"))
    }
    return parts.isEmpty ? "–" : parts.joined(separator: " · ")
  }

  private var arrangementMode: ArrangementDiagram.Mode {
    switch stream.layout.lowercased() {
    case "exclusive":
      return .replace
    case "extended":
      return .extend
    default:
      let lower = stream.appName.lowercased()
      if lower.contains("replace") || lower.contains("替换") {
        return .replace
      }
      return .extend
    }
  }

  private var activeEdge: DisplayEdge {
    guard let uuid = AppModel.clientUUID(for: stream, among: model.clients) else { return .right }
    return model.displayEdge(for: uuid)
  }

  private var layoutDescription: String {
    let layoutLabel = Formatting.layout(stream.layout)
    if !stream.appName.isEmpty {
      if let layoutLabel, !stream.appName.localizedCaseInsensitiveContains(layoutLabel) {
        return "\(stream.appName) · \(layoutLabel)"
      }
      return stream.appName
    }
    return layoutLabel ?? (arrangementMode == .replace ? String(localized: "Replace Main") : String(localized: "Extend"))
  }

  private var scaleAndCodecText: String {
    var parts: [String] = []
    if stream.displayScale > 0 {
      parts.append("\(stream.displayScale)%")
    } else if let scale = model.config?.virtualDisplayScale {
      parts.append(scale < 0 ? String(localized: "Auto") : "\(max(scale, 100))%")
    }
    if !stream.codec.isEmpty {
      var codecLabel = stream.codec
      if stream.hdr { codecLabel += " HDR" }
      if stream.yuv444 { codecLabel += " 4:4:4" }
      parts.append(codecLabel)
    }
    return parts.isEmpty ? "–" : parts.joined(separator: " · ")
  }

  private var networkIssueText: String? {
    let hasLoss = stream.clientReportedLosses > 0
    let hasHighJitter = stream.frameIntervalJitterMs >= 6.0
    guard hasLoss || hasHighJitter else { return nil }
    var parts: [String] = []
    if hasLoss {
      parts.append(String(localized: "\(stream.clientReportedLosses) loss"))
    }
    if hasHighJitter {
      let ms = String(format: "%.1f ms", stream.frameIntervalJitterMs)
      parts.append(String(localized: "\(ms) jitter"))
    }
    return parts.joined(separator: " · ")
  }

  private var videoText: String {
    var parts: [String] = []
    if stream.width > 0, stream.height > 0 {
      parts.append("\(stream.width) × \(stream.height)")
    }
    if stream.targetFps > 0 {
      parts.append("\(stream.targetFps) Hz")
    }
    return parts.isEmpty ? "–" : parts.joined(separator: " · ")
  }

  var body: some View {
    SurfaceCard(padding: 16) {
      VStack(alignment: .leading, spacing: 14) {
        if streams.count > 1 {
          Picker("Active Stream", selection: Binding(
            get: { stream.id },
            set: { selectedStreamID = $0 }
          )) {
            ForEach(streams) { item in
              Text(verbatim: item.clientName.isEmpty ? item.appName : item.clientName).tag(item.id)
            }
          }
          .pickerStyle(.segmented)
          .labelsHidden()
        }

        HStack(alignment: .top, spacing: 16) {
          ArrangementDiagram(
            mode: arrangementMode,
            compact: true,
            edge: activeEdge,
            physicalLabel: model.displayLayout.primaryPhysicalNode?.label,
            clientLabel: stream.clientName.isEmpty ? "iPad" : stream.clientName
          )
          .frame(width: 236)

          VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 10) {
              Image(systemName: Formatting.deviceSymbol(for: stream.clientName))
                .font(.system(size: 14, weight: .medium))
                .foregroundStyle(.white)
                .frame(width: 30, height: 30)
                .background(Color.accentColor, in: .circle)
                .accessibilityHidden(true)
              VStack(alignment: .leading, spacing: 1) {
                HStack(spacing: 6) {
                  Text(verbatim: stream.clientName.isEmpty ? stream.appName : stream.clientName)
                    .font(.headline)
                    .lineLimit(1)
                  if let pathLabel = Formatting.connectionPath(stream.connectionPath) {
                    Label(pathLabel, systemImage: Formatting.connectionSymbol(stream.connectionPath))
                      .font(.caption2.weight(.medium))
                      .foregroundStyle(.secondary)
                      .padding(.horizontal, 7)
                      .padding(.vertical, 2)
                      .background(.quaternary.opacity(0.65), in: .capsule)
                  }
                  if stream.micActive {
                    Label("Mic Active", systemImage: "mic.fill")
                      .font(.caption2.weight(.medium))
                      .foregroundStyle(.green)
                      .padding(.horizontal, 7)
                      .padding(.vertical, 2)
                      .background(Color.green.opacity(0.14), in: .capsule)
                  }
                  if let issue = networkIssueText {
                    HStack(spacing: 4) {
                      Image(systemName: "exclamationmark.triangle.fill")
                        .font(.system(size: 9.5))
                      Text(verbatim: issue)
                        .monospacedDigit()
                    }
                    .font(.caption2.weight(.medium))
                    .foregroundStyle(.orange)
                    .padding(.horizontal, 7)
                    .padding(.vertical, 2)
                    .background(Color.orange.opacity(0.14), in: .capsule)
                  }
                }
                Text("Streaming for \(Formatting.duration(stream.uptimeSeconds))")
                  .font(.caption)
                  .foregroundStyle(.secondary)
              }
              Spacer(minLength: 8)
              Button("Disconnect") {
                disconnecting = true
                Task {
                  await model.disconnect(stream)
                  disconnecting = false
                }
              }
              .disabled(disconnecting)
            }

            LazyVGrid(columns: [GridItem(.flexible(), spacing: 10), GridItem(.flexible(), spacing: 10)], spacing: 10) {
              MetricTile(title: "App", value: layoutDescription)
              MetricTile(title: "Video", value: videoText)
              MetricTile(title: "Scale & Codec", value: scaleAndCodecText)
              MetricTile(title: "Network", value: networkTileText)
            }
          }
        }

        liveControlsBar

        Divider()

        TelemetryChartsView(stream: stream, samples: model.samples[stream.uuid] ?? [], hostStats: model.hostStats)
      }
    }
  }

  private var liveControlsBar: some View {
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
    .padding(.horizontal, 10)
    .padding(.vertical, 7)
    .background(.quaternary.opacity(0.32), in: .rect(cornerRadius: 8))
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
            Text("Disconnect Streams").tag(StreamTimerAction.disconnect)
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

/// Paused session hero: clarifies the virtual display is kept alive and lets the user close it cleanly.
private struct PausedSessionHeroCard: View {
  let model: AppModel
  @State private var ending = false

  var body: some View {
    SurfaceCard(padding: 16) {
      HStack(alignment: .center, spacing: 16) {
        ArrangementDiagram(
          mode: .extend,
          compact: true,
          physicalLabel: model.displayLayout.primaryPhysicalNode?.label
        )
          .frame(width: 224)
        VStack(alignment: .leading, spacing: 6) {
          Label("Session paused", systemImage: "pause.circle.fill")
            .font(.subheadline.weight(.semibold))
            .foregroundStyle(.orange)
          Text(verbatim: model.sessionStatus.appName.isEmpty ? "Desktop" : model.sessionStatus.appName)
            .font(.headline)
          Text("Reconnect from VoidLink to resume, or remove the virtual display below.")
            .font(.callout)
            .foregroundStyle(.secondary)
          Button("End & Remove Display") {
            ending = true
            Task {
              await model.endPausedSession()
              ending = false
            }
          }
          .disabled(ending)
          .padding(.top, 4)
        }
        Spacer(minLength: 0)
      }
    }
  }
}

/// Ready-to-connect hero when running with no active streams: mirrors ActiveStreamHeroCard with
/// a standby display arrangement preview and a 2×2 summary of active host defaults.
private struct IdleReadyHeroCard: View {
  let model: AppModel

  private var primaryClient: PairedClient? {
    if let id = model.selectedDeviceID, let match = model.clients.first(where: { $0.id == id }) {
      return match
    }
    return model.clients.first
  }

  private var previewMode: ArrangementDiagram.Mode {
    if primaryClient?.virtualDisplayLayout == "exclusive" {
      return .replace
    }
    return .extend
  }

  private var previewEdge: DisplayEdge {
    guard let client = primaryClient else { return .right }
    return model.displayEdge(for: client.uuid)
  }

  private var desktopSummaryText: String {
    switch primaryClient?.virtualDisplayLayout {
    case "extended":
      String(localized: "Extend")
    case "exclusive":
      String(localized: "Replace Main")
    default:
      String(localized: "Desktop (Auto)")
    }
  }

  private var scaleAndCodecText: String {
    guard let cfg = model.config else { return "–" }
    let effectiveScale = primaryClient?.virtualDisplayScaleOverride ?? cfg.virtualDisplayScale
    let scale = effectiveScale < 0 ? String(localized: "Auto") : "\(max(effectiveScale, 100))%"
    let codec: String = switch cfg.hevcMode {
    case 1: "H.264"
    case 2: "HEVC SDR"
    case 3: "HEVC Main10"
    default: "HEVC HDR"
    }
    return "\(scale) · \(codec)"
  }

  private var audioSummaryText: String {
    guard let cfg = model.config else { return "–" }
    switch (cfg.streamAudio, cfg.streamMicrophone) {
    case (true, true):
      return "\(String(localized: "Mac Audio")) · \(String(localized: "Microphone"))"
    case (true, false):
      return String(localized: "Mac Audio")
    case (false, true):
      return String(localized: "Microphone")
    case (false, false):
      return String(localized: "Off")
    }
  }

  private var connectionsSummaryText: String {
    guard let cfg = model.config else { return "–" }
    var parts: [String] = []
    if cfg.usbWiredStreaming { parts.append("USB") }
    parts.append("LAN")
    if cfg.ipv6Enabled { parts.append("IPv6") }
    return parts.joined(separator: " · ")
  }

  var body: some View {
    SurfaceCard(padding: 16) {
      HStack(alignment: .top, spacing: 16) {
        Button {
          model.selectedPage = .apps
        } label: {
          ArrangementDiagram(
            mode: previewMode,
            compact: true,
            edge: previewEdge,
            physicalLabel: model.displayLayout.primaryPhysicalNode?.label,
            clientLabel: primaryClient?.name ?? "iPad",
            standby: true
          )
          .frame(width: 236)
        }
        .buttonStyle(.plain)
        .help("Desktop Arrangement")

        VStack(alignment: .leading, spacing: 12) {
          HStack(spacing: 10) {
            Image(systemName: "ipad.landscape")
              .font(.system(size: 14, weight: .medium))
              .foregroundStyle(.green)
              .frame(width: 30, height: 30)
              .background(Color.green.opacity(0.14), in: .circle)
              .accessibilityHidden(true)

            VStack(alignment: .leading, spacing: 1) {
              Text("Ready to Connect")
                .font(.headline)
              Text("On the iPad, open VoidLink, then choose this Mac and Desktop.")
                .font(.caption)
                .foregroundStyle(.secondary)
                .lineLimit(2)
            }

            Spacer(minLength: 8)

            HStack(spacing: 8) {
              if model.clients.isEmpty || model.permissions.hasActionableIssue ||
                  !(model.audioDrivers.virtualSpeakerInstalled && model.audioDrivers.virtualMicrophoneInstalled) {
                Button("Setup Guide") {
                  model.onboardingPresented = true
                }
              }
              Button {
                model.openPairingFlow()
              } label: {
                Label("Pair Device…", systemImage: "plus")
              }
              .buttonStyle(.borderedProminent)
            }
          }

          LazyVGrid(columns: [GridItem(.flexible(), spacing: 10), GridItem(.flexible(), spacing: 10)], spacing: 10) {
            MetricTile(title: "Desktop", value: desktopSummaryText)
            MetricTile(title: "Scale & Codec", value: scaleAndCodecText)
            MetricTile(title: "Audio", value: audioSummaryText)
            MetricTile(title: "Connections", value: connectionsSummaryText)
          }
        }
      }
    }
  }
}

/// Compact macOS permissions & virtual audio readiness card.
private struct HostReadinessSection: View {
  let model: AppModel
  let openPrivacySettings: () -> Void
  let openAudioSettings: () -> Void

  private var audioDriversReady: Bool {
    model.audioDrivers.virtualSpeakerInstalled && model.audioDrivers.virtualMicrophoneInstalled
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 8) {
      HStack {
        Text("Host Readiness")
          .font(.subheadline.weight(.semibold))
          .foregroundStyle(.secondary)
        Spacer()
        Button("Diagnostics") {
          model.openDiagnostics(.doctor)
        }
        .buttonStyle(.link)
        .font(.callout)
        Text(verbatim: "·")
          .foregroundStyle(.tertiary)
        Button("All Permissions") {
          openPrivacySettings()
        }
        .buttonStyle(.link)
        .font(.callout)
      }
      .padding(.horizontal, 2)

      SurfaceCard(padding: 0, fillHeight: true) {
        readinessRow(title: "Screen Recording") {
          permissionStatus(model.permissions.screenRecording, pane: .screenRecording)
        }
        Divider().padding(.leading, 14)
        readinessRow(title: "Accessibility") {
          permissionStatus(model.permissions.accessibility, pane: .accessibility)
        }
        Divider().padding(.leading, 14)
        readinessRow(title: "Local Network") {
          permissionStatus(model.permissions.localNetwork, pane: .localNetwork)
        }
        Divider().padding(.leading, 14)
        readinessRow(title: "Virtual Audio") {
          if model.permissions.systemAudio == .denied {
            HStack(spacing: 8) {
              Text("Not Allowed").foregroundStyle(.orange)
              Button("Open Settings…") { MacPrivacyPane.microphone.open() }
                .controlSize(.small)
            }
          } else if audioDriversReady && model.audioDrivers.needsUpdate {
            HStack(spacing: 8) {
              Text("Update Available").foregroundStyle(.orange)
              if AudioDriverStatus.hasBundledDrivers() {
                Button("Update Drivers…") {
                  Task { await model.installBundledAudioDrivers() }
                }
                .controlSize(.small)
                .disabled(model.installingAudioDrivers)
              } else {
                Button("Open Settings…") { openAudioSettings() }
                  .controlSize(.small)
              }
            }
          } else if audioDriversReady {
            Label("Installed", systemImage: "checkmark")
              .foregroundStyle(.green)
          } else {
            HStack(spacing: 8) {
              Text("Not Installed").foregroundStyle(.orange)
              if AudioDriverStatus.hasBundledDrivers() {
                Button("Install Drivers…") {
                  Task { await model.installBundledAudioDrivers() }
                }
                .controlSize(.small)
                .disabled(model.installingAudioDrivers)
              } else {
                Button("Open Settings…") { openAudioSettings() }
                  .controlSize(.small)
              }
            }
          }
        }
      }
    }
    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
  }

  private func readinessRow<Trailing: View>(title: LocalizedStringKey, @ViewBuilder trailing: () -> Trailing) -> some View {
    HStack {
      Text(title).font(.callout)
      Spacer(minLength: 8)
      trailing().font(.callout)
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 10)
  }

  @ViewBuilder private func permissionStatus(_ state: PermissionState, pane: MacPrivacyPane) -> some View {
    switch state {
    case .granted:
      Label("Allowed", systemImage: "checkmark")
        .foregroundStyle(.green)
    case .denied:
      HStack(spacing: 8) {
        Text("Not Allowed").foregroundStyle(.orange)
        Button("Open Settings…") { pane.open() }
          .controlSize(.small)
      }
    case .systemManaged:
      Text("Managed by macOS").foregroundStyle(.secondary)
    case .unknown:
      Text("Unknown").foregroundStyle(.secondary)
    }
  }
}

/// Paired devices summary card matching RecentStreamsSection's grouped row style.
private struct PairedDevicesSection: View {
  let model: AppModel

  private func subtitle(for client: PairedClient) -> (text: String, warning: Bool) {
    if !client.enabled {
      return (String(localized: "Access paused"), true)
    }
    if client.permissions.isViewOnly {
      return (String(localized: "View-only"), true)
    }
    if let seen = client.lastSeen {
      return (Formatting.when(seen), false)
    }
    return (String(localized: "Paired"), false)
  }

  private func layoutLabel(for client: PairedClient) -> String {
    switch client.virtualDisplayLayout {
    case "extended": String(localized: "Extend")
    case "exclusive": String(localized: "Replace Main")
    default: String(localized: "Auto")
    }
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 8) {
      HStack {
        Text("Paired Devices")
          .font(.subheadline.weight(.semibold))
          .foregroundStyle(.secondary)
        Spacer()
        Button("Devices") {
          model.selectedPage = .devices
        }
        .buttonStyle(.link)
        .font(.callout)
      }
      .padding(.horizontal, 2)

      SurfaceCard(padding: 0, fillHeight: true) {
        if model.clients.isEmpty {
          VStack(alignment: .leading, spacing: 4) {
            Text("No paired devices yet")
              .font(.callout.weight(.medium))
            Text("Pair an iPad or Moonlight client to stream your Mac.")
              .font(.caption)
              .foregroundStyle(.secondary)
              .fixedSize(horizontal: false, vertical: true)
          }
          .padding(14)
        } else {
          ForEach(Array(model.clients.prefix(4).enumerated()), id: \.element.id) { index, client in
            if index > 0 {
              Divider().padding(.leading, 14)
            }
            let sub = subtitle(for: client)
            Button {
              model.showDevice(id: client.id)
            } label: {
              HStack(alignment: .center, spacing: 10) {
                Image(systemName: Formatting.deviceSymbol(for: client.name))
                  .foregroundStyle(.tertiary)
                  .frame(width: 18)
                VStack(alignment: .leading, spacing: 2) {
                  Text(verbatim: client.name.isEmpty ? client.uuid : client.name)
                    .font(.callout.weight(.medium))
                    .lineLimit(1)
                  Text(verbatim: sub.text)
                    .font(.caption)
                    .foregroundStyle(sub.warning ? AnyShapeStyle(Color.orange) : AnyShapeStyle(.secondary))
                    .lineLimit(1)
                }
                Spacer(minLength: 6)
                Text(verbatim: layoutLabel(for: client))
                  .font(.caption)
                  .foregroundStyle(.secondary)
                Image(systemName: "chevron.right")
                  .font(.caption2.weight(.semibold))
                  .foregroundStyle(.tertiary)
              }
              .padding(.horizontal, 14)
              .padding(.vertical, 9)
              .contentShape(.rect)
            }
            .buttonStyle(.plain)
          }
        }
      }
    }
    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
  }
}

/// Hero card when the service is stopped or in an error state.
private struct StoppedOrErrorHeroCard: View {
  let model: AppModel

  var body: some View {
    let summary = model.summary
    SurfaceCard(padding: 24) {
      VStack(spacing: 8) {
        Image(systemName: summary.menuBarSymbol)
          .font(.system(size: 28, weight: .light))
          .foregroundStyle(summary.tone == .problem ? Color.red : Color.secondary)
        Text(verbatim: summary.title)
          .font(.headline)
        Text(verbatim: summary.detail)
          .font(.callout)
          .foregroundStyle(.secondary)
          .multilineTextAlignment(.center)
          .frame(maxWidth: 420)
        HStack(spacing: 10) {
          if model.canControlService, !model.phase.isBusy {
            Button("Start Service") {
              model.startService()
            }
            .buttonStyle(.borderedProminent)
          }
          if case .failed = model.phase {
            Button("Open Logs") {
              model.openDiagnostics(.logs)
            }
          }
        }
        .padding(.top, 4)
      }
      .frame(maxWidth: .infinity)
    }
  }
}

/// Management-by-exception permission banner: stays hidden when all checkable permissions look
/// good, and expands into an actionable orange card only when a permission is denied.
private struct PermissionStrip: View {
  let model: AppModel
  let openPrivacySettings: () -> Void

  private var deniedItems: [(title: String, detail: String, pane: MacPrivacyPane)] {
    var items: [(String, String, MacPrivacyPane)] = []
    if model.permissions.screenRecording == .denied {
      items.append((String(localized: "Screen Recording"),
                    String(localized: "Captures your Mac and virtual displays."), .screenRecording))
    }
    if model.permissions.accessibility == .denied {
      items.append((String(localized: "Accessibility"),
                    String(localized: "Delivers keyboard, mouse, touch, and Apple Pencil input."), .accessibility))
    }
    if model.permissions.localNetwork == .denied {
      items.append((String(localized: "Local Network"),
                    String(localized: "Without it, home Wi-Fi connections look remote."), .localNetwork))
    }
    if model.permissions.systemAudio == .denied {
      let audioPane: MacPrivacyPane = (model.config?.audioSink ?? "").isEmpty ? .screenRecording : .microphone
      items.append((String(localized: "System Audio Recording"),
                    String(localized: "Needed for the configured legacy audio sink."), audioPane))
    }
    return items
  }

  var body: some View {
    if !deniedItems.isEmpty {
      VStack(alignment: .leading, spacing: 10) {
        ForEach(Array(deniedItems.enumerated()), id: \.offset) { _, item in
          HStack(spacing: 12) {
            Image(systemName: "exclamationmark.triangle.fill")
              .foregroundStyle(.orange)
            VStack(alignment: .leading, spacing: 2) {
              Text(verbatim: item.title)
                .font(.callout.weight(.semibold))
              Text(verbatim: item.detail)
                .font(.caption)
                .foregroundStyle(.secondary)
            }
            Spacer(minLength: 8)
            Button("Open Settings…") {
              item.pane.open()
            }
          }
        }
        HStack {
          Spacer()
          Button("All Permissions") {
            openPrivacySettings()
          }
          .buttonStyle(.link)
          .font(.caption)
        }
      }
      .padding(14)
      .frame(maxWidth: .infinity, alignment: .leading)
      .background(Color.orange.opacity(0.10), in: .rect(cornerRadius: 12))
      .overlay(
        RoundedRectangle(cornerRadius: 12)
          .strokeBorder(Color.orange.opacity(0.28), lineWidth: 0.75)
      )
    }
  }
}

/// Recent completed sessions with click-to-inspect diagnostics and a direct shortcut to Logs.
private struct RecentStreamsSection: View {
  let model: AppModel
  let onSelect: (SessionSummary) -> Void

  var body: some View {
    VStack(alignment: .leading, spacing: 8) {
      HStack {
        Text("Recent Streams")
          .font(.subheadline.weight(.semibold))
          .foregroundStyle(.secondary)
        Spacer()
        Button("Logs") {
          model.openDiagnostics(.logs)
        }
        .buttonStyle(.link)
        .font(.callout)
      }
      .padding(.horizontal, 2)

      SurfaceCard(padding: 0) {
        if model.recent.isEmpty {
          VStack(alignment: .leading, spacing: 4) {
            Text("No streams yet")
              .font(.callout.weight(.medium))
            Text("Completed streams will appear here with frame rate and network diagnostics.")
              .font(.caption)
              .foregroundStyle(.secondary)
          }
          .padding(14)
        } else {
          ForEach(Array(model.recent.enumerated()), id: \.element.id) { index, session in
            if index > 0 {
              Divider().padding(.leading, 14)
            }
            Button {
              onSelect(session)
            } label: {
              HStack(alignment: .center, spacing: 10) {
                Image(systemName: Formatting.deviceSymbol(for: session.clientName))
                  .foregroundStyle(.tertiary)
                  .frame(width: 18)
                VStack(alignment: .leading, spacing: 2) {
                  HStack(spacing: 6) {
                    Text(verbatim: session.clientName.isEmpty ? session.appName : session.clientName)
                      .font(.callout.weight(.medium))
                    if session.verdict == "degraded" || session.verdict == "failed" {
                      Circle()
                        .fill(session.verdict == "failed" ? Color.red : Color.orange)
                        .frame(width: 6, height: 6)
                        .accessibilityHidden(true)
                    }
                  }
                  Text(verbatim: [Formatting.when(session.startTime), Formatting.connectionPath(session.connectionPath)]
                    .compactMap { $0 }.joined(separator: " · "))
                    .font(.caption)
                    .foregroundStyle(.secondary)
                }
                Spacer()
                VStack(alignment: .trailing, spacing: 2) {
                  Text(verbatim: Formatting.duration(session.durationSeconds))
                    .font(.callout)
                    .monospacedDigit()
                  if !session.appName.isEmpty {
                    Text(verbatim: session.appName)
                      .font(.caption)
                      .foregroundStyle(.secondary)
                  }
                }
                Image(systemName: "chevron.right")
                  .font(.caption2.weight(.semibold))
                  .foregroundStyle(.tertiary)
              }
              .padding(.horizontal, 14)
              .padding(.vertical, 9)
              .contentShape(.rect)
            }
            .buttonStyle(.plain)
          }
        }
      }
    }
  }
}
