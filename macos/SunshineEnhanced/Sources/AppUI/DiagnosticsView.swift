import AppKit
import HostKit
import SwiftUI
import UniformTypeIdentifiers

/// Unified Tools page: compact horizontal sub-bar switching between Diagnostics & Network,
/// Test Toolbox, and Live Logs so every tool (especially Logs) gets the full window width.
public struct DiagnosticsView: View {
  let model: AppModel
  @Environment(\.openSettings) private var openSettings

  public init(model: AppModel) {
    self.model = model
  }

  private var issueCount: Int {
    DoctorSummary.totalProblems(for: model)
  }

  public var body: some View {
    let tabBinding = Binding<DiagnosticsTab>(
      get: { model.selectedDiagnosticsTab },
      set: { model.selectedDiagnosticsTab = $0 }
    )

    VStack(spacing: 0) {
      HStack(spacing: 12) {
        Picker("Tools", selection: tabBinding) {
          Text("Diagnostics & Network").tag(DiagnosticsTab.doctor)
          Text("Test Toolbox").tag(DiagnosticsTab.toolbox)
          Text("History").tag(DiagnosticsTab.history)
          Text("Logs").tag(DiagnosticsTab.logs)
        }
        .pickerStyle(.segmented)
        .labelsHidden()
        .fixedSize()

        Spacer(minLength: 8)

        if model.selectedDiagnosticsTab != .doctor && issueCount > 0 {
          Button {
            model.selectedDiagnosticsTab = .doctor
          } label: {
            Label("\(issueCount) items need attention", systemImage: "exclamationmark.triangle.fill")
              .font(.caption.weight(.medium))
              .foregroundStyle(.orange)
              .padding(.horizontal, 9)
              .padding(.vertical, 4)
              .background(Color.orange.opacity(0.13), in: .capsule)
          }
          .buttonStyle(.plain)
        }
      }
      .padding(.horizontal, 20)
      .padding(.vertical, 9)
      .background(Color(nsColor: .underPageBackgroundColor).opacity(0.45))

      Divider()

      Group {
        switch model.selectedDiagnosticsTab {
        case .doctor:
          DoctorPane(model: model) { tab in
            model.selectedSettingsTab = tab
            openSettings()
          }
        case .toolbox:
          ToolboxView(model: model)
        case .history:
          SessionHistoryView(model: model)
        case .logs:
          LogsView(model: model)
        }
      }
      .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
  }
}

/// Shared diagnostics issue calculation so the Tools sidebar count always matches `DoctorPane`.
enum DoctorSummary {
  @MainActor
  static func desktopAppPresent(in model: AppModel) -> Bool {
    model.appsLoaded && model.hasSystemDesktop
  }

  @MainActor
  static func complete(_ model: AppModel) -> Bool {
    model.phase == .running && model.hostLoaded && !model.hostRefreshFailed && model.appsLoaded && model.logsLoaded &&
      model.permissions.checksComplete
  }

  @MainActor
  static func audioReady(in model: AppModel) -> Bool {
    model.audioDrivers.virtualSpeakerInstalled && model.audioDrivers.virtualMicrophoneInstalled
  }

  @MainActor
  static func deniedPermissionsCount(in model: AppModel) -> Int {
    [
      model.permissions.screenRecording,
      model.permissions.systemAudio,
      model.permissions.accessibility,
      model.permissions.localNetwork,
    ].filter { $0 == .denied }.count
  }

  @MainActor
  static func totalProblems(for model: AppModel, findings: [LogFinding]? = nil) -> Int {
    let activeFindings = findings ?? LogDiagnostics.analyze(model.logEntries)
    var n = 0
    if model.phase != .running { n += 1 }
    if model.hostLoaded {
      n += deniedPermissionsCount(in: model)
      if !audioReady(in: model) { n += 1 }
    }
    if model.appsLoaded && !desktopAppPresent(in: model) { n += 1 }
    if model.logsLoaded { n += activeFindings.count }
    return n
  }
}

/// Consolidated Diagnostics & Network pane: local offline log diagnostics, host addresses & ports
/// with on-demand public IPv4 probe, and system component readiness checks.
private struct DoctorPane: View {
  let model: AppModel
  let openSettingsTab: (SettingsTab) -> Void

  @State private var scanning = false
  @State private var lastCheck: Date?
  @State private var showComponents: Bool?
  @State private var exporting = false
  @State private var touchHelper = TouchHelperStatus.current()
  @State private var probedPublicIP: String?
  @State private var probingIP = false
  @State private var probeFailed = false
  @State private var copiedPorts = false

  private var cfg: ServiceConfig { model.config ?? ServiceConfig() }

  private var logFindings: [LogFinding] {
    LogDiagnostics.analyze(model.logEntries)
  }

  private var desktopAppPresent: Bool {
    DoctorSummary.desktopAppPresent(in: model)
  }

  private var audioReady: Bool {
    DoctorSummary.audioReady(in: model)
  }

  private var deniedPermissionsCount: Int {
    DoctorSummary.deniedPermissionsCount(in: model)
  }

  private var totalProblems: Int {
    DoctorSummary.totalProblems(for: model, findings: logFindings)
  }

  private var touchHelperStatusText: String {
    switch touchHelper.state {
    case .ready: String(localized: "Active")
    case .missingEntitlement: String(localized: "Needs HID Entitlement")
    case .unsupportedOS: String(localized: "Fallback Mode")
    case .missingBundle: String(localized: "Fallback Mode")
    }
  }

  var body: some View {
    let base = cfg.basePort
    let tcpPorts = "\(base - 5), \(base), \(base + 21)"
    let udpPorts = "\(base + 9)–\(base + 12)"

    ScrollView {
      VStack(alignment: .leading, spacing: 18) {
        HStack {
          VStack(alignment: .leading, spacing: 2) {
            Text("Diagnostics & Network")
              .font(.system(size: 22, weight: .semibold))
            Text("Inspects log issues, network addresses, ports, and host components.")
              .font(.caption)
              .foregroundStyle(.secondary)
          }
          Spacer(minLength: 8)
          if let lastCheck {
            Text(lastCheck, style: .time).font(.caption).foregroundStyle(.secondary)
          }
          Button {
            exportDiagnostics()
          } label: {
            Label("Export ZIP…", systemImage: "square.and.arrow.up")
          }
          .disabled(model.phase != .running || exporting)

          Button {
            runCheck()
          } label: {
            if scanning {
              ProgressView().controlSize(.small)
            } else {
              Label("Run Check", systemImage: "arrow.clockwise")
            }
          }
          .buttonStyle(.borderedProminent)
          .disabled(scanning)
        }

        let complete = DoctorSummary.complete(model)
        let issues = totalProblems
        HStack(spacing: 12) {
          if issues > 0 {
            Label("\(issues) items need attention", systemImage: "exclamationmark.triangle.fill")
              .foregroundStyle(.orange)
          } else if !complete || scanning {
            Label("Checks incomplete", systemImage: "questionmark.circle")
              .foregroundStyle(.secondary)
          } else {
            Label("Host checks passed", systemImage: "checkmark.circle.fill").foregroundStyle(.green)
          }
          Spacer()
          if !model.hostLoaded && model.phase == .running {
            Text("Host status unavailable").font(.callout)
          } else if model.appsLoaded && !desktopAppPresent {
            Button("Restore Desktop") { Task { await model.restoreSystemDesktopApp() } }
          }
        }
        .font(.headline)
        .padding(14)
        .background((issues > 0 ? Color.orange : complete ? Color.green : Color.secondary).opacity(0.09),
                    in: .rect(cornerRadius: 12))

        // Local Log Analysis
        VStack(alignment: .leading, spacing: 8) {
          HStack {
            Text("Log Diagnostics")
              .font(.subheadline.weight(.semibold))
              .foregroundStyle(.secondary)
            Spacer()
            Button("Open Logs") {
              model.selectedDiagnosticsTab = .logs
            }
            .buttonStyle(.link)
            .font(.callout)
          }
          .padding(.horizontal, 2)

          SurfaceCard(padding: 0) {
            if !model.logsLoaded {
              Text("Logs unavailable").foregroundStyle(.secondary).padding(14)
            } else if logFindings.isEmpty {
              HStack(spacing: 10) {
                Image(systemName: "checkmark.circle.fill")
                  .foregroundStyle(.green)
                VStack(alignment: .leading, spacing: 2) {
                  Text("No error patterns detected in recent logs")
                    .font(.callout.weight(.medium))
                  Text("Scanned \(model.logEntries.count) recent log entries for encoder, display, audio, and network issues.")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                }
                Spacer()
              }
              .padding(14)
            } else {
              ForEach(Array(logFindings.enumerated()), id: \.element.id) { idx, finding in
                if idx > 0 {
                  Divider().padding(.leading, 14)
                }
                HStack(alignment: .top, spacing: 10) {
                  Image(systemName: finding.severity == .error ? "xmark.circle.fill" : "exclamationmark.triangle.fill")
                    .foregroundStyle(finding.severity == .error ? Color.red : Color.orange)
                    .padding(.top, 2)
                  VStack(alignment: .leading, spacing: 3) {
                    HStack(spacing: 6) {
                      Text(verbatim: findingTitle(finding.kind))
                        .font(.callout.weight(.semibold))
                      Text(verbatim: "×\(finding.occurrences)")
                        .font(.caption2.weight(.medium))
                        .foregroundStyle(.secondary)
                        .padding(.horizontal, 5)
                        .padding(.vertical, 1)
                        .background(.quaternary.opacity(0.6), in: .capsule)
                    }
                    Text(verbatim: findingDetail(finding.kind))
                      .font(.caption)
                      .foregroundStyle(.secondary)
                      .fixedSize(horizontal: false, vertical: true)
                    Text(verbatim: finding.sampleLine)
                      .font(.system(size: 10.5, design: .monospaced))
                      .foregroundStyle(.tertiary)
                      .lineLimit(2)
                      .padding(.top, 2)
                  }
                  Spacer(minLength: 8)
                  remediationButton(for: finding.remediation)
                }
                .padding(14)
              }
            }
          }
        }

        // Connectivity & Ports
        VStack(alignment: .leading, spacing: 8) {
          HStack {
            Text("Connectivity & Ports")
              .font(.subheadline.weight(.semibold))
              .foregroundStyle(.secondary)
            Spacer()
            Button(copiedPorts ? String(localized: "Copied") : String(localized: "Copy Ports")) {
              copyToPasteboard("TCP: \(tcpPorts)\nUDP: \(udpPorts)")
              copiedPorts = true
              Task {
                try? await Task.sleep(for: .seconds(1.5))
                copiedPorts = false
              }
            }
            .buttonStyle(.link)
            .font(.callout)
            Text(verbatim: "·")
              .foregroundStyle(.tertiary)
            Button("Network Settings…") {
              openSettingsTab(.network)
            }
            .buttonStyle(.link)
            .font(.callout)
          }
          .padding(.horizontal, 2)

          SurfaceCard(padding: 0) {
            infoRow(title: "LAN Address") {
              if let lan = model.addresses.lanIPv4 {
                CopyableAddressPill(title: "LAN", address: lan)
              } else {
                Text("Unavailable").foregroundStyle(.secondary)
              }
            }
            Divider().padding(.leading, 14)
            infoRow(title: "Global IPv6") {
              if let v6 = model.addresses.globalIPv6 {
                HStack(spacing: 8) {
                  if !cfg.ipv6Enabled {
                    Text("IPv6 Off").font(.caption).foregroundStyle(.orange)
                  }
                  CopyableAddressPill(title: "IPv6", address: v6)
                }
              } else {
                Text("Not detected").foregroundStyle(.secondary)
              }
            }
            Divider().padding(.leading, 14)
            infoRow(title: "Public IPv4") {
              HStack(spacing: 8) {
                if let configured = cfg.externalIP, !configured.isEmpty {
                  CopyableAddressPill(title: "WAN", address: configured)
                } else {
                  if let ip = probedPublicIP {
                    CopyableAddressPill(title: "WAN", address: ip)
                  } else if probeFailed {
                    Text("Lookup failed").foregroundStyle(.orange)
                  } else {
                    Text("Not checked").foregroundStyle(.secondary)
                  }
                  if probingIP {
                    ProgressView().controlSize(.small)
                  } else {
                    Button("Check") {
                      probeExternalIP()
                    }
                    .controlSize(.small)
                  }
                }
              }
            }
            if !model.hostInfo.netInterface.isEmpty {
              Divider().padding(.leading, 14)
              infoRow(title: "Active Interface") {
                let speed = model.hostInfo.netLinkSpeedMbps > 0 ? " · \(model.hostInfo.netLinkSpeedMbps) Mbps" : ""
                Text(verbatim: "\(model.hostInfo.netInterface)\(speed)")
                  .monospaced()
                  .foregroundStyle(.secondary)
              }
            }
            Divider().padding(.leading, 14)
            infoRow(title: "Router Ports") {
              Text(verbatim: "TCP \(tcpPorts) · UDP \(udpPorts)")
                .monospaced()
                .foregroundStyle(.secondary)
                .textSelection(.enabled)
            }
          }
        }

        DisclosureGroup(isExpanded: Binding(
          get: { showComponents ?? (!complete || issues > 0 || model.audioDrivers.needsUpdate) },
          set: { showComponents = $0 }
        )) {
          SurfaceCard(padding: 0) {
            checkRow(title: "Streaming Service", ok: model.phase == .running,
                     status: model.phase == .running ? String(localized: "Running") : model.summary.short) {
              if model.canControlService, model.phase != .running, !model.phase.isBusy {
                Button("Start Service") { model.startService() }.controlSize(.small)
              }
            }
            if model.hostLoaded {
              Divider().padding(.leading, 14)
              checkRow(
                title: "macOS Permissions",
                ok: deniedPermissionsCount == 0 && model.permissions.checksComplete,
                status: deniedPermissionsCount > 0
                  ? String(localized: "\(deniedPermissionsCount) Not Allowed")
                  : (model.permissions.checksComplete ? String(localized: "Allowed") : String(localized: "Unknown")),
                neutral: deniedPermissionsCount == 0 && !model.permissions.checksComplete
              ) {
                Button("Permissions…") { openSettingsTab(.privacy) }.controlSize(.small)
              }
              Divider().padding(.leading, 14)
              checkRow(
                title: "Virtual Audio Drivers",
                ok: audioReady && !model.audioDrivers.needsUpdate,
                status: !audioReady
                  ? String(localized: "Not Installed")
                  : (model.audioDrivers.needsUpdate ? String(localized: "Update Available") : String(localized: "Installed")),
                neutral: audioReady && model.audioDrivers.needsUpdate
              ) {
                if !audioReady || model.audioDrivers.needsUpdate {
                  if AudioDriverStatus.hasBundledDrivers() {
                    Button(audioReady ? String(localized: "Update Drivers…") : String(localized: "Install Drivers…")) {
                      Task { await model.installBundledAudioDrivers() }
                    }
                    .controlSize(.small)
                    .disabled(model.installingAudioDrivers)
                  } else {
                    Button("Open Settings…") { openSettingsTab(.audio) }.controlSize(.small)
                  }
                }
              }
            }
            Divider().padding(.leading, 14)
            checkRow(title: "Virtual Touchscreen Helper", ok: touchHelper.isActive,
                     status: touchHelperStatusText,
                     neutral: !touchHelper.isActive) {
              EmptyView()
            }
            Divider().padding(.leading, 14)
            checkRow(title: "Built-in Desktop Entry", ok: desktopAppPresent,
                     status: !model.appsLoaded ? String(localized: "Unknown") :
                       desktopAppPresent ? String(localized: "In apps.json") : String(localized: "Not in apps.json"),
                     neutral: !model.appsLoaded) {
              if model.appsLoaded, !desktopAppPresent, model.phase == .running {
                Button("Restore") {
                  Task { await model.restoreSystemDesktopApp() }
                }
                .controlSize(.small)
              }
            }
          }
        } label: {
          Text("System Components").font(.headline)
        }
      }
      .padding(.horizontal, 24)
      .padding(.vertical, 18)
    }
    .task {
      touchHelper = TouchHelperStatus.current()
      if model.phase == .running, !model.logsLoaded {
        await model.refreshLogs()
      }
    }
  }

  private func runCheck() {
    showComponents = nil
    scanning = true
    touchHelper = TouchHelperStatus.current()
    Task {
      await model.refreshPermissions()
      await model.refresh(full: true)
      await model.refreshLogs()
      lastCheck = Date()
      scanning = false
    }
  }

  private func probeExternalIP() {
    probingIP = true
    probeFailed = false
    Task {
      let ip = await PublicIPProbe.fetchIPv4()
      probedPublicIP = ip
      probeFailed = ip == nil
      probingIP = false
    }
  }

  private func exportDiagnostics() {
    exporting = true
    Task {
      defer { exporting = false }
      guard let data = await model.exportLogsZip() else { return }
      let panel = NSSavePanel()
      panel.allowedContentTypes = [.zip]
      panel.nameFieldStringValue = "sunshine-enhanced-diagnostics.zip"
      guard panel.runModal() == .OK, let destination = panel.url else { return }
      do {
        try data.write(to: destination, options: .atomic)
      } catch {
        model.setNotice(String(localized: "Couldn't save the diagnostics archive."))
      }
    }
  }

  private func infoRow<Trailing: View>(title: LocalizedStringKey, @ViewBuilder trailing: () -> Trailing) -> some View {
    HStack {
      Text(title).font(.callout)
      Spacer(minLength: 8)
      trailing().font(.callout)
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 10)
  }

  private func checkRow<Action: View>(title: LocalizedStringKey, ok: Bool, status: String,
                                      neutral: Bool = false, @ViewBuilder action: () -> Action) -> some View {
    HStack(spacing: 10) {
      Text(title).font(.callout)
      Spacer(minLength: 8)
      if ok {
        Label(status, systemImage: "checkmark")
          .font(.callout)
          .foregroundStyle(.green)
      } else {
        Text(verbatim: status)
          .font(.callout)
          .foregroundStyle(neutral ? Color.secondary : Color.orange)
      }
      action()
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 10)
  }

  private func findingTitle(_ kind: LogFinding.Kind) -> String {
    switch kind {
    case .encoderFailure: String(localized: "Video encoder initialization failed")
    case .permissionDenied: String(localized: "macOS privacy permission denied")
    case .virtualDisplay: String(localized: "Virtual display creation failed")
    case .portBind: String(localized: "Network port already in use")
    case .audioCapture: String(localized: "Audio routing issue detected")
    case .networkLoss: String(localized: "Network congestion or packet loss")
    }
  }

  private func findingDetail(_ kind: LogFinding.Kind) -> String {
    switch kind {
    case .encoderFailure:
      String(localized: "VideoToolbox failed to start or probe an encoder. Check Screen Recording permission or switch HEVC mode in Display settings.")
    case .permissionDenied:
      String(localized: "The service reported missing Screen Recording, Accessibility, or Local Network access. Grant the missing permission in System Settings.")
    case .virtualDisplay:
      String(localized: "macOS could not create or attach the virtual display. Restarting the service or verifying Desktop entries usually recovers it.")
    case .portBind:
      String(localized: "Another process is bound to the configured streaming port. Change the Base Port in Network settings or stop the conflicting app.")
    case .audioCapture:
      String(localized: "Audio capture or virtual speaker/microphone initialization reported an error. Check Virtual Audio Drivers in Audio settings.")
    case .networkLoss:
      String(localized: "Repeated packet loss or IDR keyframe recovery appeared in logs. Try USB wired streaming, lower Max Bitrate, or raise FEC in Network settings.")
    }
  }

  @ViewBuilder private func remediationButton(for remediation: LogFinding.Remediation) -> some View {
    switch remediation {
    case .openPrivacy:
      Button("Permissions…") { openSettingsTab(.privacy) }.controlSize(.small)
    case .openDisplay:
      Button("Display Settings…") { openSettingsTab(.display) }.controlSize(.small)
    case .openAudio:
      Button("Audio…") { openSettingsTab(.audio) }.controlSize(.small)
    case .openNetwork:
      Button("Network…") { openSettingsTab(.network) }.controlSize(.small)
    case .openDesktop:
      Button("Apps") { model.selectedPage = .apps }.controlSize(.small)
    case .restartService:
      if model.canControlService {
        Button("Restart Service") { model.requestServiceRestart() }.controlSize(.small)
      }
    }
  }
}
