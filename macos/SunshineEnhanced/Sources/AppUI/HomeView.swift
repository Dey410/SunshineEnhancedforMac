import AppKit
import HostKit
import SwiftUI

extension MacOSPermissions {
  var checksComplete: Bool {
    ![screenRecording, accessibility, localNetwork, systemAudio].contains(.unknown)
  }
}

enum StreamHealth {
  static func recentLosses(in samples: [SessionSample]) -> Int {
    guard let last = samples.last,
          let baseline = samples.first(where: { last.timestamp.timeIntervalSince($0.timestamp) <= 10 })
    else { return 0 }
    return max(0, last.clientReportedLosses - baseline.clientReportedLosses)
  }
}

/// Home: this Mac and its state, what keeps it from streaming, the displays with the devices or
/// the stream on them, the switches for what changes between streams, and the latest stream.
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
                  model.requestServiceRestart()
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

        HostHeaderBar(model: model, confirmingStop: $confirmingStop) { open(.network) }

        AttentionCard(model: model, openSettings: open)

        console

        if model.phase == .running && model.hostLoaded {
          if model.streams.isEmpty {
            QuickControls(model: model)
          }
          LastStreamCard(model: model) { session in
            inspectedSession = session
          }
        }
      }
      .frame(maxWidth: 1180)
      .padding(.horizontal, 24)
      .padding(.vertical, 18)
      .frame(maxWidth: .infinity)
    }
    .modifier(StopServiceConfirmation(isPresented: $confirmingStop, model: model))
    .sheet(item: $inspectedSession) { session in
      SessionDetailSheet(model: model, session: session)
    }
    .onReceive(NotificationCenter.default.publisher(for: NSApplication.didBecomeActiveNotification)) { _ in
      Task { await model.refreshPermissions() }
    }
  }

  private func open(_ tab: SettingsTab) {
    model.selectedSettingsTab = tab
    openSettings()
  }

  private func selectedStream(in streams: [ActiveSession]) -> ActiveSession? {
    if let selectedStreamID, let match = streams.first(where: { $0.id == selectedStreamID }) {
      return match
    }
    return streams.first
  }

  @ViewBuilder private var console: some View {
    let streams = model.streams
    if model.phase == .running, let stream = selectedStream(in: streams) {
      StreamConsole(model: model, streams: streams, stream: stream, selectedStreamID: $selectedStreamID)
        .id(stream.id)
    } else if model.isPausedSession {
      PausedConsole(model: model)
    } else if model.phase == .running {
      if model.hostLoaded {
        IdleConsole(model: model, openSettings: open)
      } else if model.loadingHost {
        ProgressView().frame(maxWidth: .infinity, minHeight: 240)
      } else {
        ContentUnavailableView {
          Label("Host status unavailable", systemImage: "desktopcomputer")
        } actions: {
          Button("Re-check") { Task { await model.refresh(full: true) } }
        }
      }
    } else {
      StoppedOrErrorHeroCard(model: model)
    }
  }
}

/// This Mac: its name over the one line that says how it is doing, then the addresses to connect
/// to and the service's menu.
private struct HostHeaderBar: View {
  let model: AppModel
  @Binding var confirmingStop: Bool
  let openNetworkSettings: () -> Void
  private static let symbol = MacModel.symbol(forProductName: MacModel.productName())

  private var hostLoadSummary: String? {
    guard model.phase == .running else { return nil }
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
    let status = model.readiness
    HStack(alignment: .center, spacing: 12) {
      Image(systemName: Self.symbol)
        .font(.system(size: 32, weight: .light))
        .foregroundStyle(.secondary)
        .frame(width: 42)
        .accessibilityHidden(true)

      VStack(alignment: .leading, spacing: 3) {
        Text(verbatim: model.hostName)
          .font(.system(size: 21, weight: .semibold))
          .lineLimit(1)
          .help(model.hostName)
        HStack(spacing: 6) {
          StatusDot(tone: status.tone, size: 8)
          Text(verbatim: status.text)
            .fontWeight(.semibold)
            .foregroundStyle(status.tone == .stopped ? Color.secondary : status.tone.color)
            .fixedSize()
          if let load = hostLoadSummary {
            Text(verbatim: load)
              .foregroundStyle(.secondary)
              .monospacedDigit()
              .lineLimit(1)
              .truncationMode(.tail)
              .padding(.leading, 4)
          }
        }
        .font(.callout)
      }

      Spacer(minLength: 10)

      HStack(spacing: 6) {
        if model.phase == .running, let lan = model.addresses.lanIPv4 {
          CopyableAddressPill(title: "LAN", address: lan)
        }
        if model.phase == .running, model.config?.ipv6Enabled == true, let global = model.addresses.globalIPv6 {
          CopyableAddressPill(title: "IPv6", address: global)
        } else if model.phase == .running, model.config != nil, model.config?.ipv6Enabled == false, model.addresses.globalIPv6 != nil {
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
        model.requestServiceRestart()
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
      .frame(maxWidth: .infinity, minHeight: 270)
    }
  }
}

/// Something that keeps this Mac from streaming properly, with the way to fix it.
struct AttentionItem: Identifiable {
  let title: String
  let detail: String
  let state: String
  /// The service couldn't tell, which is not yet a problem.
  var unknown = false
  let button: String
  let action: () -> Void
  let id: String

  /// Nothing when everything is in order. During a stream only missing permissions count, since
  /// installing audio drivers would interrupt it.
  @MainActor
  static func all(in model: AppModel, openSettings: @escaping (SettingsTab) -> Void) -> [AttentionItem] {
    guard model.phase == .running, model.hostLoaded else { return [] }
    let permissions = model.permissions
    let openSettingsTitle = String(localized: "Open Settings…")
    var items: [AttentionItem] = []
    func add(_ state: PermissionState, _ id: String, title: String, detail: String,
             pane: MacPrivacyPane) {
      guard state == .denied || (state == .unknown && model.streams.isEmpty) else { return }
      let unknown = state == .unknown
      items.append(AttentionItem(title: title, detail: detail,
                                 state: unknown ? String(localized: "Unknown") : String(localized: "Not Allowed"),
                                 unknown: unknown, button: openSettingsTitle, action: pane.open, id: id))
    }
    add(permissions.screenRecording, "screen", title: String(localized: "Screen Recording"),
        detail: String(localized: "Captures your Mac and virtual displays."), pane: .screenRecording)
    add(permissions.accessibility, "accessibility", title: String(localized: "Accessibility"),
        detail: String(localized: "Delivers keyboard, mouse, touch, and Apple Pencil input."), pane: .accessibility)
    add(permissions.localNetwork, "network", title: String(localized: "Local Network"),
        detail: String(localized: "Without it, home Wi-Fi connections look remote."), pane: .localNetwork)
    add(permissions.systemAudio, "audio", title: String(localized: "System Audio Recording"),
        detail: String(localized: "Needed for the configured legacy audio sink."),
        pane: (model.config?.audioSink ?? "").isEmpty ? .screenRecording : .microphone)

    if model.streams.isEmpty {
      let bundled = AudioDriverStatus.hasBundledDrivers()
      let install = {
        if bundled {
          Task { await model.installBundledAudioDrivers() }
        } else {
          openSettings(.audio)
        }
      }
      if !DoctorSummary.audioReady(in: model) {
        items.append(AttentionItem(title: String(localized: "Virtual Audio Drivers"),
                                   detail: String(localized: "Install the virtual audio drivers to route audio cleanly."),
                                   state: String(localized: "Not Installed"),
                                   button: bundled ? String(localized: "Install Drivers…") : openSettingsTitle,
                                   action: { install() }, id: "drivers"))
      } else if model.audioDrivers.needsUpdate {
        items.append(AttentionItem(title: String(localized: "Virtual Audio Drivers"),
                                   detail: String(localized: "Update drivers so virtual audio devices hide automatically when not streaming."),
                                   state: String(localized: "Update Available"),
                                   button: bundled ? String(localized: "Update Drivers…") : openSettingsTitle,
                                   action: { install() }, id: "drivers"))
      }
    }
    return items
  }
}

/// What needs attention, one line each. Shows nothing when nothing does.
private struct AttentionCard: View {
  let model: AppModel
  let openSettings: (SettingsTab) -> Void

  var body: some View {
    let items = AttentionItem.all(in: model, openSettings: openSettings)
    if !items.isEmpty {
      SurfaceCard(padding: 0) {
        HStack(spacing: 14) {
          Text("\(items.count) items need attention")
            .font(.callout.weight(.semibold))
          Spacer(minLength: 8)
          Button("Setup Guide") { model.onboardingPresented = true }
          Button("All Permissions") { openSettings(.privacy) }
        }
        .buttonStyle(.link)
        .font(.callout)
        .padding(.horizontal, 14)
        .padding(.vertical, 10)

        ForEach(items) { item in
          Divider().padding(.leading, 40)
          HStack(spacing: 10) {
            Image(systemName: item.unknown ? "questionmark.circle" : "exclamationmark.triangle.fill")
              .foregroundStyle(item.unknown ? Color.secondary : Color.orange)
              .frame(width: 16)
              .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 1) {
              Text(verbatim: item.title)
                .font(.callout.weight(.medium))
              Text(verbatim: item.detail)
                .font(.caption)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            }
            Spacer(minLength: 8)
            Text(verbatim: item.state)
              .font(.callout)
              .foregroundStyle(item.unknown ? Color.secondary : Color.orange)
              .fixedSize()
            Button(item.button, action: item.action)
              .controlSize(.small)
              .disabled(item.id == "drivers" && model.installingAudioDrivers)
          }
          .padding(.horizontal, 14)
          .padding(.vertical, 8)
        }
      }
    }
  }
}

/// The latest stream to end on one line, which opens its diagnostics, and the way to the others.
private struct LastStreamCard: View {
  let model: AppModel
  let onSelect: (SessionSummary) -> Void

  var body: some View {
    if let session = model.recent.first {
      SurfaceCard(padding: 0) {
        HStack(spacing: 0) {
          Button { onSelect(session) } label: { row(session) }
            .buttonStyle(HoverHighlightButtonStyle())
          Divider()
          Button { model.openHistory() } label: {
            Text("View All")
              .font(.callout)
              .foregroundStyle(.link)
              .padding(.horizontal, 14)
              .frame(maxHeight: .infinity)
          }
          .buttonStyle(HoverHighlightButtonStyle())
        }
        .fixedSize(horizontal: false, vertical: true)
      }
      .clipShape(.rect(cornerRadius: 14))
    } else if !model.clients.isEmpty, model.streams.isEmpty {
      SurfaceCard(padding: 14) {
        VStack(alignment: .leading, spacing: 4) {
          Text("No streams yet")
            .font(.callout.weight(.medium))
          Text("On the iPad, open VoidLink, then choose this Mac and Desktop.")
            .font(.callout)
            .foregroundStyle(.secondary)
        }
      }
    }
  }

  private func row(_ session: SessionSummary) -> some View {
    let details = [Formatting.when(session.startTime), Formatting.connectionPath(session.connectionPath),
                   Formatting.duration(session.durationSeconds)]
      .compactMap { $0 }
      .joined(separator: " · ")
    return HStack(spacing: 10) {
      Image(systemName: "clock.arrow.circlepath")
        .foregroundStyle(.secondary)
        .frame(width: 16)
        .accessibilityHidden(true)
      Text("Last Stream")
        .foregroundStyle(.secondary)
        .fixedSize()
      Text(verbatim: session.clientName.isEmpty ? session.appName : session.clientName)
        .fontWeight(.medium)
        .lineLimit(1)
        .layoutPriority(1)
      Text(verbatim: details)
        .foregroundStyle(.secondary)
        .monospacedDigit()
        .lineLimit(1)
      Spacer(minLength: 0)
      Group {
        switch session.verdict {
        case "degraded":
          Label("Degraded", systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange)
        case "failed":
          Label("Heavy Packet Loss", systemImage: "xmark.circle.fill").foregroundStyle(.red)
        default:
          EmptyView()
        }
      }
      .font(.caption.weight(.medium))
      .fixedSize()
      Image(systemName: "chevron.right")
        .font(.caption2.weight(.semibold))
        .foregroundStyle(.tertiary)
        .accessibilityHidden(true)
    }
    .font(.callout)
    .padding(.horizontal, 14)
    .padding(.vertical, 10)
  }
}
