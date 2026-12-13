import AppKit
import HostKit
import SwiftUI
import UniformTypeIdentifiers

/// Diagnostics & Network: the way from this Mac to the streaming device and where it breaks, what
/// needs attention, what is fine, and what a connection from outside takes.
struct DoctorView: View {
  let model: AppModel
  let openSettingsTab: (SettingsTab) -> Void

  @State private var linkCheck: LinkCheck?
  @State private var selectedStreamID: String?
  @State private var checking = false
  @State private var exporting = false
  @State private var touchHelper = TouchHelperStatus.current()

  init(model: AppModel, linkCheck: LinkCheck? = nil, openSettingsTab: @escaping (SettingsTab) -> Void) {
    self.model = model
    self.openSettingsTab = openSettingsTab
    _linkCheck = State(initialValue: linkCheck)
  }

  private var cfg: ServiceConfig { model.config ?? ServiceConfig() }

  /// The stream the connection card shows: the chosen one, else one with trouble.
  private var stream: ActiveSession? {
    model.streams.first { $0.id == selectedStreamID } ?? DoctorSummary.unstableStream(in: model) ?? model.streams.first
  }

  /// The last check while it still says something about this stream.
  private var currentCheck: LinkCheck? {
    guard var check = linkCheck, Date().timeIntervalSince(check.date) < LinkCheck.lifetime else { return nil }
    if check.streamID != stream?.uuid { check.device = nil }
    return check
  }

  private var diagnosis: ConnectionDiagnosis {
    ConnectionDiagnosis(path: stream?.connectionPath, device: stream.flatMap(model.deviceName) ?? "iPad",
                        health: stream.map(model.health) ?? ConnectionHealth(), check: currentCheck,
                        usesWiFi: model.addresses.usesWiFi, usbOn: model.config?.usbWiredStreaming == true)
  }

  /// Everything wrong, with what only this page's check has found.
  private func problemCount(_ findings: [LogFinding]) -> Int {
    let found = DoctorSummary.totalProblems(for: model, findings: findings)
    return diagnosis.level == .problem && DoctorSummary.unstableStream(in: model) == nil ? found + 1 : found
  }

  var body: some View {
    let findings = LogDiagnostics.analyze(model.logEntries)
    let checks = self.checks(findings)
    let attention = checks.filter { $0.level == .problem || $0.level == .notice }

    ScrollView {
      VStack(alignment: .leading, spacing: 18) {
        header(problems: problemCount(findings))

        ConnectionCard(model: model, stream: stream, check: currentCheck, diagnosis: diagnosis, checking: checking,
                       selection: Binding(get: { stream?.id }, set: { selectedStreamID = $0 }),
                       openNetworkSettings: { openSettingsTab(.network) })

        if !attention.isEmpty {
          section(title: "Needs Attention") {
            SurfaceCard(padding: 0) {
              ForEach(Array(attention.enumerated()), id: \.element.id) { index, check in
                if index > 0 { Divider().padding(.leading, 44) }
                AttentionRow(check: check)
              }
            }
          }
        }

        section(title: "Checks") {
          LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 10), count: 3), spacing: 10) {
            ForEach(checks.filter { $0.level == .fine || $0.level == .neutral }) { CheckTile(check: $0) }
          }
        }

        section(title: "Connecting from Outside") {
          OutsideAccessCard(model: model, cfg: cfg)
        } trailing: {
          Button("Network Settings…") { openSettingsTab(.network) }
            .buttonStyle(.link)
            .font(.callout)
        }
      }
      .padding(.horizontal, 24)
      .padding(.vertical, 18)
      .frame(maxWidth: 1080)
      .frame(maxWidth: .infinity)
    }
    .task {
      touchHelper = TouchHelperStatus.current()
      if model.phase == .running, !model.logsLoaded {
        await model.refreshLogs()
      }
    }
  }

  private func section(title: LocalizedStringKey, @ViewBuilder content: () -> some View,
                       @ViewBuilder trailing: () -> some View = { EmptyView() }) -> some View {
    VStack(alignment: .leading, spacing: 8) {
      HStack {
        Text(title)
          .font(.subheadline.weight(.semibold))
          .foregroundStyle(.secondary)
        Spacer()
        trailing()
      }
      .padding(.horizontal, 2)
      content()
    }
  }

  // MARK: - Header

  private func header(problems: Int) -> some View {
    HStack(spacing: 10) {
      VStack(alignment: .leading, spacing: 2) {
        Text("Diagnostics & Network")
          .font(.title3.weight(.semibold))
        Group {
          if checking {
            Text("Checking… this takes a few seconds.").foregroundStyle(.secondary)
          } else if problems > 0 {
            Text("\(problems) items need attention").foregroundStyle(.orange)
          } else if !DoctorSummary.complete(model) {
            Text("Checks incomplete").foregroundStyle(.secondary)
          } else {
            Text("No problems found").foregroundStyle(.secondary)
          }
        }
        .font(.caption)
      }
      Spacer(minLength: 8)
      Button {
        exportDiagnostics()
      } label: {
        Label("Export ZIP…", systemImage: "square.and.arrow.up")
      }
      .disabled(model.phase != .running || exporting)

      Button {
        runCheck()
      } label: {
        HStack(spacing: 5) {
          if checking {
            ProgressView().controlSize(.mini)
          } else {
            Image(systemName: "waveform.path.ecg")
          }
          Text("Run Check")
        }
      }
      .buttonStyle(.borderedProminent)
      .disabled(checking)
    }
  }

  // MARK: - Checks

  private func checks(_ findings: [LogFinding]) -> [DoctorCheck] {
    [serviceCheck, permissionCheck, audioCheck] + logChecks(findings) + [desktopCheck, touchCheck]
  }

  private var serviceCheck: DoctorCheck {
    var check = DoctorCheck(id: "service", title: String(localized: "Streaming Service"), symbol: "dot.radiowaves.left.and.right",
                            level: model.phase == .running ? .fine : model.phase.isBusy ? .neutral : .problem,
                            status: model.phase == .running ? String(localized: "Running") : model.summary.short)
    if check.level == .problem, model.canControlService {
      check.fix = .init(title: String(localized: "Start Service")) { model.startService() }
    }
    return check
  }

  private var permissionCheck: DoctorCheck {
    let open = { openSettingsTab(.privacy) }
    var check = DoctorCheck(id: "permissions", title: String(localized: "macOS Permissions"), symbol: "lock.shield",
                            level: .neutral, status: String(localized: "Unknown"), open: open)
    guard model.hostLoaded else { return check }
    let permissions = model.permissions
    let denied = [
      (permissions.screenRecording, String(localized: "Screen Recording")),
      (permissions.systemAudio, String(localized: "System Audio Recording")),
      (permissions.accessibility, String(localized: "Accessibility")),
      (permissions.localNetwork, String(localized: "Local Network")),
    ].filter { $0.0 == .denied }.map(\.1)
    if !denied.isEmpty {
      check.level = .problem
      let names = denied.joined(separator: String(localized: ", "))
      check.status = String(localized: "Not allowed: \(names)")
      check.fix = .init(title: String(localized: "Permissions…"), run: open)
    } else if permissions.checksComplete {
      check.level = .fine
      check.status = String(localized: "Allowed")
    }
    return check
  }

  private var audioCheck: DoctorCheck {
    let open = { openSettingsTab(.audio) }
    var check = DoctorCheck(id: "audio", title: String(localized: "Virtual Audio Drivers"), symbol: "speaker.wave.2",
                            level: .neutral, status: String(localized: "Unknown"), open: open)
    guard model.hostLoaded else { return check }
    let installed = DoctorSummary.audioReady(in: model)
    if installed, !model.audioDrivers.needsUpdate {
      check.level = .fine
      check.status = String(localized: "Installed")
      return check
    }
    check.level = installed ? .notice : .problem
    check.status = installed ? String(localized: "Update Available") : String(localized: "Not Installed")
    if AudioDriverStatus.hasBundledDrivers() {
      check.fix = .init(title: installed ? String(localized: "Update Drivers…") : String(localized: "Install Drivers…"),
                        disabled: model.installingAudioDrivers) {
        Task { await model.installBundledAudioDrivers() }
      }
    } else {
      check.fix = .init(title: String(localized: "Open Settings…"), run: open)
    }
    return check
  }

  private func logChecks(_ findings: [LogFinding]) -> [DoctorCheck] {
    let open = { model.selectedDiagnosticsTab = .logs }
    guard model.logsLoaded, !findings.isEmpty else {
      return [DoctorCheck(
        id: "log", title: String(localized: "Log"), symbol: "doc.text.magnifyingglass",
        level: model.logsLoaded ? .fine : .neutral,
        status: model.logsLoaded ? String(localized: "No known errors in the last \(model.logEntries.count) entries")
          : String(localized: "Unavailable"),
        open: open)]
    }
    return findings.map { finding in
      DoctorCheck(id: "log-\(finding.id)", title: finding.title, symbol: "doc.text.magnifyingglass", level: .problem,
                  isError: finding.severity == .error, status: finding.detail, count: finding.occurrences,
                  sample: finding.sampleLine, open: open, fix: fix(for: finding.remediation))
    }
  }

  private var desktopCheck: DoctorCheck {
    let present = DoctorSummary.desktopAppPresent(in: model)
    var check = DoctorCheck(id: "desktop", title: String(localized: "Built-in Desktop Entry"), symbol: "menubar.dock.rectangle",
                            level: !model.appsLoaded ? .neutral : present ? .fine : .problem,
                            status: !model.appsLoaded ? String(localized: "Unknown") : present ? String(localized: "Available")
                              : String(localized: "Devices can't open this Mac's desktop without it."),
                            open: { model.selectedPage = .apps })
    if check.level == .problem, model.phase == .running {
      check.fix = .init(title: String(localized: "Restore")) { Task { await model.restoreSystemDesktopApp() } }
    }
    return check
  }

  private var touchCheck: DoctorCheck {
    let status = switch touchHelper.state {
    case .ready: String(localized: "Active")
    case .missingEntitlement: String(localized: "Needs HID Entitlement")
    case .unsupportedOS, .missingBundle: String(localized: "Fallback Mode")
    }
    return DoctorCheck(id: "touch", title: String(localized: "Virtual Touchscreen Helper"), symbol: "hand.tap",
                       level: touchHelper.isActive ? .fine : .neutral, status: status)
  }

  private func fix(for remediation: LogFinding.Remediation) -> DoctorCheck.Fix? {
    switch remediation {
    case .openPrivacy: .init(title: String(localized: "Permissions…")) { openSettingsTab(.privacy) }
    case .openDisplay: .init(title: String(localized: "Display Settings…")) { openSettingsTab(.display) }
    case .openAudio: .init(title: String(localized: "Audio…")) { openSettingsTab(.audio) }
    case .openNetwork: .init(title: String(localized: "Network…")) { openSettingsTab(.network) }
    case .openDesktop: .init(title: String(localized: "Apps")) { model.selectedPage = .apps }
    case .restartService:
      model.canControlService ? .init(title: String(localized: "Restart Service")) { model.requestServiceRestart() } : nil
    }
  }

  // MARK: - Actions

  private func runCheck() {
    checking = true
    touchHelper = TouchHelperStatus.current()
    Task {
      let stream = self.stream
      async let link = LinkCheck.run(router: model.addresses.router, stream: stream)
      await model.refreshPermissions()
      await model.refresh(full: true)
      await model.refreshLogs()
      linkCheck = await link
      checking = false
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
}

// MARK: - Connection

/// The way from this Mac to the streaming device, how each part of it does, and what that means.
private struct ConnectionCard: View {
  let model: AppModel
  let stream: ActiveSession?
  let check: LinkCheck?
  let diagnosis: ConnectionDiagnosis
  let checking: Bool
  @Binding var selection: String?
  let openNetworkSettings: () -> Void
  private static let macSymbol = MacModel.symbol(forProductName: MacModel.productName())

  private var path: String? { stream?.connectionPath }
  private var health: ConnectionHealth { stream.map(model.health) ?? ConnectionHealth() }
  private var isRemote: Bool { path == "router" || path == "beyond_network" }

  var body: some View {
    SurfaceCard(padding: 0) {
      if model.streams.count > 1 {
        Picker("Active Stream", selection: $selection) {
          ForEach(model.streams) { Text(verbatim: model.deviceName(of: $0) ?? $0.appName).tag(Optional($0.id)) }
        }
        .pickerStyle(.segmented)
        .labelsHidden()
        .fixedSize()
        .frame(maxWidth: .infinity)
        .padding(.top, 14)
      }

      HStack(alignment: .top, spacing: 0) {
        RouteNode(symbol: Self.macSymbol, name: String(localized: "This Mac"), address: model.addresses.lanIPv4)
        if path == "usb" || path == "this_mac" {
          RouteLink(medium: path == "usb" ? String(localized: "USB cable") : "", symbol: "cable.connector",
                    state: streamState, checking: false)
        } else {
          RouteLink(medium: macMedium, symbol: model.addresses.usesWiFi ? "wifi" : "cable.connector.horizontal",
                    state: state(of: check?.router), checking: checking)
          RouteNode(symbol: "wifi.router", name: String(localized: "Router"), address: model.addresses.router)
          RouteLink(medium: stream == nil ? "" : isRemote ? String(localized: "Internet") : "Wi-Fi",
                    symbol: isRemote ? "globe" : "wifi", state: deviceState, checking: checking && stream != nil)
        }
        RouteNode(symbol: stream.map { Formatting.deviceSymbol(for: $0.clientName) } ?? "ipad.landscape",
                  name: stream.map { model.deviceName(of: $0) ?? "iPad" } ?? String(localized: "No device"),
                  address: deviceAddress, dimmed: stream == nil)
      }
      .padding(.horizontal, 24)
      .padding(.top, 22)
      .padding(.bottom, 18)

      Divider()
      conclusion
    }
  }

  private var macMedium: String {
    if model.addresses.usesWiFi { return "Wi-Fi" }
    let speed = model.hostInfo.netLinkSpeedMbps
    let cable = String(localized: "Network cable")
    return speed > 0 ? "\(cable) · \(speed) Mbps" : cable
  }

  private var deviceAddress: String? {
    guard let stream, stream.connectionPath != "usb", stream.connectionPath != "this_mac", !stream.clientAddress.isEmpty
    else { return nil }
    return LinkProbe.plain(stream.clientAddress)
  }

  private func state(of result: PingResult?) -> RouteLink.State {
    guard let result else { return .init(level: .unknown, text: String(localized: "Not checked")) }
    guard result.answered else { return .init(level: .unknown, text: String(localized: "No answer to the test")) }
    let loss = String(format: "%.0f%%", result.loss * 100)
    let slowest = Int(result.slowest.rounded(.up))
    return .init(level: result.isPoor ? .poor : .good, text: String(localized: "\(loss) lost · \(slowest) ms at most"))
  }

  /// What the stream itself says about the way to its device.
  private var streamState: RouteLink.State {
    health.isUnstable ? .init(level: .poor, text: String(localized: "\(health.recent) interruptions in a minute"))
      : .init(level: .good, text: String(localized: "Steady"))
  }

  private var deviceState: RouteLink.State {
    guard stream != nil else { return .init(level: .missing, text: "") }
    guard let result = check?.device, result.answered else { return streamState }
    return health.isUnstable && !result.isPoor ? streamState : state(of: result)
  }

  private var conclusion: some View {
    let (symbol, color): (String, Color) = switch diagnosis.level {
    case .idle: ("info.circle", .secondary)
    case .good: ("checkmark.circle.fill", .green)
    case .problem: ("exclamationmark.triangle.fill", .orange)
    }
    return HStack(alignment: .top, spacing: 10) {
      Image(systemName: symbol)
        .foregroundStyle(color)
        .frame(width: 20)
        .accessibilityHidden(true)
      VStack(alignment: .leading, spacing: 2) {
        Text(verbatim: diagnosis.title)
          .font(.callout.weight(.semibold))
        Text(verbatim: diagnosis.detail)
          .font(.caption)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
      }
      Spacer(minLength: 12)
      if diagnosis.cableHelps, model.config?.usbWiredStreaming != true {
        Button("Network Settings…", action: openNetworkSettings)
          .controlSize(.small)
      }
    }
    .padding(14)
    .frame(maxWidth: .infinity, alignment: .leading)
    .background(diagnosis.level == .problem ? Color.orange.opacity(0.08) : .clear,
                in: UnevenRoundedRectangle(bottomLeadingRadius: 14, bottomTrailingRadius: 14))
    .accessibilityElement(children: .combine)
  }
}

/// One end of the way, or the router in its middle.
private struct RouteNode: View {
  static let iconHeight: CGFloat = 48
  let symbol: String
  let name: String
  let address: String?
  var dimmed = false

  var body: some View {
    VStack(spacing: 7) {
      Image(systemName: symbol)
        .font(.system(size: 21))
        .foregroundStyle(dimmed ? AnyShapeStyle(.tertiary) : AnyShapeStyle(.primary))
        .frame(width: 60, height: Self.iconHeight)
        .background(.quaternary.opacity(dimmed ? 0.25 : 0.5), in: .rect(cornerRadius: 12))
        .accessibilityHidden(true)
      Text(verbatim: name)
        .font(.callout.weight(.medium))
        .foregroundStyle(dimmed ? .secondary : .primary)
        .lineLimit(1)
        .truncationMode(.middle)
        .help(name)
      if let address {
        CopyableAddressPill(address: address)
      }
    }
    .frame(width: 150)
  }
}

/// The way between two nodes: what it runs over, and how it does.
private struct RouteLink: View {
  enum Level { case unknown, good, poor, missing }

  struct State {
    var level: Level
    var text: String
  }

  let medium: String
  let symbol: String
  let state: State
  let checking: Bool

  private var color: Color {
    switch state.level {
    case .good: .green
    case .poor: .orange
    case .unknown, .missing: Color(nsColor: .tertiaryLabelColor)
    }
  }

  var body: some View {
    VStack(spacing: 6) {
      Label(medium, systemImage: symbol)
        .font(.caption)
        .foregroundStyle(.secondary)
        .opacity(medium.isEmpty ? 0 : 1)
        .frame(height: RouteNode.iconHeight / 2 - 7, alignment: .bottom)
      HorizontalLine()
        .stroke(color, style: StrokeStyle(lineWidth: 2, lineCap: .round,
                                          dash: state.level == .poor || state.level == .missing ? [5, 5] : []))
        .frame(height: 2)
      Group {
        if checking {
          Text("Checking…").foregroundStyle(.secondary)
        } else {
          Text(verbatim: state.text)
            .fontWeight(state.level == .poor ? .semibold : .regular)
            .foregroundStyle(state.level == .poor ? AnyShapeStyle(.orange) : AnyShapeStyle(.secondary))
        }
      }
      .font(.caption)
      .monospacedDigit()
      .multilineTextAlignment(.center)
    }
    .lineLimit(2)
    .frame(maxWidth: .infinity)
    // Into the nodes' empty margins, up to their icons.
    .padding(.horizontal, -34)
    .accessibilityElement(children: .combine)
  }
}

private struct HorizontalLine: Shape {
  func path(in rect: CGRect) -> Path {
    Path { path in
      path.move(to: CGPoint(x: rect.minX, y: rect.midY))
      path.addLine(to: CGPoint(x: rect.maxX, y: rect.midY))
    }
  }
}

// MARK: - Checks

/// One thing the page checks, and how to fix it.
private struct DoctorCheck: Identifiable {
  enum Level { case fine, neutral, notice, problem }

  struct Fix {
    var title: String
    var disabled = false
    var run: () -> Void
  }

  var id: String
  var title: String
  var symbol: String
  var level: Level
  var isError = false
  var status: String
  var count = 1
  var sample: String?
  /// Where to see more about it.
  var open: (() -> Void)?
  var fix: Fix?
}

/// A problem, why it matters, and the button that fixes it.
private struct AttentionRow: View {
  let check: DoctorCheck

  var body: some View {
    HStack(alignment: .top, spacing: 10) {
      Image(systemName: check.level == .notice ? "arrow.down.circle.fill" : check.isError ? "xmark.circle.fill" : "exclamationmark.triangle.fill")
        .foregroundStyle(check.level == .notice ? Color.accentColor : check.isError ? .red : .orange)
        .frame(width: 20)
        .padding(.top, 1)
        .accessibilityHidden(true)
      VStack(alignment: .leading, spacing: 2) {
        HStack(spacing: 6) {
          Text(verbatim: check.title)
            .font(.callout.weight(.semibold))
          if check.count > 1 {
            Text(verbatim: "×\(check.count)")
              .font(.caption2.weight(.medium))
              .foregroundStyle(.secondary)
              .padding(.horizontal, 5)
              .padding(.vertical, 1)
              .background(.quaternary.opacity(0.6), in: .capsule)
          }
        }
        Text(verbatim: check.status)
          .font(.caption)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
        if let sample = check.sample {
          Text(verbatim: sample)
            .font(.system(size: 10.5, design: .monospaced))
            .foregroundStyle(.tertiary)
            .lineLimit(1)
            .truncationMode(.tail)
            .help(sample)
            .padding(.top, 2)
        }
      }
      Spacer(minLength: 12)
      HStack(spacing: 8) {
        if check.sample != nil, let open = check.open {
          Button("Open Logs", action: open)
            .buttonStyle(.link)
            .font(.caption)
        }
        if let fix = check.fix {
          Button(fix.title, action: fix.run)
            .disabled(fix.disabled)
            .controlSize(.small)
        }
      }
      .fixedSize()
    }
    .padding(14)
  }
}

/// Something that is fine, or that can't be told, in as little room as it deserves.
private struct CheckTile: View {
  let check: DoctorCheck

  var body: some View {
    Button {
      check.open?()
    } label: {
      HStack(spacing: 10) {
        Image(systemName: check.symbol)
          .font(.system(size: 15))
          .foregroundStyle(.secondary)
          .frame(width: 24)
          .accessibilityHidden(true)
        VStack(alignment: .leading, spacing: 1) {
          Text(verbatim: check.title)
            .font(.callout.weight(.medium))
          Text(verbatim: check.status)
            .font(.caption)
            .foregroundStyle(.secondary)
            .help(check.status)
        }
        .lineLimit(1)
        Spacer(minLength: 4)
        Image(systemName: check.level == .fine ? "checkmark.circle.fill" : "minus.circle")
          .foregroundStyle(check.level == .fine ? AnyShapeStyle(.green) : AnyShapeStyle(.tertiary))
          .accessibilityHidden(true)
      }
      .padding(.horizontal, 12)
      .padding(.vertical, 10)
    }
    .buttonStyle(HoverHighlightButtonStyle(cornerRadius: 12))
    .allowsHitTesting(check.open != nil)
    .background(Color(nsColor: .controlBackgroundColor), in: .rect(cornerRadius: 12))
    .overlay(RoundedRectangle(cornerRadius: 12).strokeBorder(Color(nsColor: .separatorColor).opacity(0.6), lineWidth: 0.5))
  }
}

// MARK: - Outside access

/// The addresses and ports a device needs to reach this Mac from another network.
private struct OutsideAccessCard: View {
  let model: AppModel
  let cfg: ServiceConfig
  @State private var publicIP: String?
  @State private var looking = false
  @State private var failed = false
  @State private var copied = false

  private var tcpPorts: String { "\(cfg.basePort - 5), \(cfg.basePort), \(cfg.basePort + 21)" }
  private var udpPorts: String { "\(cfg.basePort + 9)–\(cfg.basePort + 12)" }

  var body: some View {
    SurfaceCard(padding: 0) {
      HStack(alignment: .top, spacing: 0) {
        column(title: "Public IPv4") {
          if let address = cfg.externalIP.flatMap({ $0.isEmpty ? nil : $0 }) ?? publicIP {
            CopyableAddressPill(address: address)
          } else {
            HStack(spacing: 8) {
              if failed {
                Text("Lookup failed").foregroundStyle(.orange)
              } else {
                Text("Not checked").foregroundStyle(.secondary)
              }
              if looking {
                ProgressView().controlSize(.small)
              } else {
                Button("Check") { lookUp() }.controlSize(.small)
              }
            }
          }
        }
        Divider()
        column(title: "Global IPv6") {
          if let address = model.addresses.globalIPv6 {
            HStack(spacing: 8) {
              CopyableAddressPill(address: address)
              if !cfg.ipv6Enabled {
                Text("IPv6 Off").font(.caption).foregroundStyle(.orange)
              }
            }
          } else {
            Text("Not detected").foregroundStyle(.secondary)
          }
        }
        Divider()
        column(title: "Router Ports") {
          HStack(spacing: 8) {
            VStack(alignment: .leading, spacing: 2) {
              Text(verbatim: "TCP \(tcpPorts)")
              Text(verbatim: "UDP \(udpPorts)")
            }
            .font(.caption)
            .monospacedDigit()
            .textSelection(.enabled)
            Spacer(minLength: 4)
            Button {
              copyToPasteboard("TCP: \(tcpPorts)\nUDP: \(udpPorts)")
              copied = true
              Task {
                try? await Task.sleep(for: .seconds(1.5))
                copied = false
              }
            } label: {
              Image(systemName: copied ? "checkmark" : "doc.on.doc")
                .foregroundStyle(copied ? AnyShapeStyle(.green) : AnyShapeStyle(.secondary))
            }
            .buttonStyle(.plain)
            .help("Copy Ports")
            .accessibilityLabel(Text("Copy Ports"))
          }
        }
      }
      .fixedSize(horizontal: false, vertical: true)
    }
  }

  private func column(title: LocalizedStringKey, @ViewBuilder content: () -> some View) -> some View {
    VStack(alignment: .leading, spacing: 6) {
      Text(title)
        .font(.caption)
        .foregroundStyle(.secondary)
      content()
        .font(.callout)
        .frame(minHeight: 28, alignment: .leading)
    }
    .padding(14)
    .frame(maxWidth: .infinity, alignment: .leading)
  }

  private func lookUp() {
    looking = true
    failed = false
    Task {
      publicIP = await PublicIPProbe.fetchIPv4()
      failed = publicIP == nil
      looking = false
    }
  }
}

// MARK: - Log findings

private extension LogFinding {
  var title: String {
    switch kind {
    case .encoderFailure: String(localized: "Video encoder initialization failed")
    case .permissionDenied: String(localized: "macOS privacy permission denied")
    case .virtualDisplay: String(localized: "Virtual display creation failed")
    case .portBind: String(localized: "Network port already in use")
    case .audioCapture: String(localized: "Audio routing issue detected")
    case .networkLoss: String(localized: "Network congestion or packet loss")
    }
  }

  var detail: String {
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
}
