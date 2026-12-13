import HostKit
import SwiftUI

/// Home's main card, the same frame in every state: the displays on a stage, a panel about them
/// beside it, and a strip of details below.
private struct HomeConsole<Stage: View, Panel: View, Strip: View>: View {
  @ViewBuilder var stage: () -> Stage
  @ViewBuilder var panel: () -> Panel
  @ViewBuilder var strip: () -> Strip

  var body: some View {
    SurfaceCard(padding: 0) {
      HStack(spacing: 0) {
        stage()
          .frame(maxWidth: .infinity, maxHeight: .infinity)
          .background {
            LinearGradient(colors: [Color.accentColor.opacity(0.11), Color.accentColor.opacity(0.03)],
                           startPoint: .top, endPoint: .bottom)
          }
        Divider()
        panel()
          .frame(width: 280)
          .frame(maxHeight: .infinity, alignment: .top)
      }
      .frame(minHeight: 244)
      .fixedSize(horizontal: false, vertical: true)
      strip()
    }
    .clipShape(.rect(cornerRadius: 14))
  }
}

extension ArrangementDiagram.Mode {
  /// How a session arranges the displays: what the service resolved or, without that, what the
  /// Desktop entry's name says.
  static func of(layout: String = "", appName: String) -> Self {
    switch layout.lowercased() {
    case "exclusive":
      return .replace
    case "extended":
      return .extend
    default:
      let name = appName.lowercased()
      return name.contains("replace") || name.contains("替换") ? .replace : .extend
    }
  }
}

/// One setting the next stream uses, which opens where it is changed.
private struct ConsoleFact: View {
  let title: LocalizedStringKey
  let value: String
  let action: () -> Void

  var body: some View {
    Button(action: action) {
      VStack(alignment: .leading, spacing: 2) {
        Text(title)
          .font(.caption)
          .foregroundStyle(.secondary)
        Text(verbatim: value)
          .font(.callout.weight(.medium))
          .monospacedDigit()
          .lineLimit(1)
          .truncationMode(.tail)
      }
      .padding(.horizontal, 14)
      .padding(.vertical, 10)
      .frame(maxWidth: .infinity, alignment: .leading)
    }
    .buttonStyle(HoverHighlightButtonStyle())
    .help(value)
  }
}

// MARK: - Ready

/// Running with no stream: pick a paired device and see how it joins this Mac's displays.
struct IdleConsole: View {
  let model: AppModel
  let openSettings: (SettingsTab) -> Void

  private var client: PairedClient? {
    model.clients.first { $0.id == model.selectedDeviceID } ?? model.clients.first
  }

  private var lockedLayout: String? {
    client.flatMap { Formatting.layout($0.virtualDisplayLayout) }
  }

  /// Home Wi-Fi counts as remote without Local Network access, so Auto replaces the main display.
  private var localNetworkDenied: Bool {
    lockedLayout == nil && model.permissions.localNetwork == .denied
  }

  private var layoutExplanation: String {
    switch client?.virtualDisplayLayout {
    case "extended":
      String(localized: "Always uses Extend for this device, overriding VoidLink's Desktop entry.")
    case "exclusive":
      String(localized: "Always uses Replace Main for this device, overriding VoidLink's Desktop entry.")
    default:
      localNetworkDenied
        ? String(localized: "Local Network is not allowed: Home Wi-Fi is treated as remote and uses Replace Main.")
        : String(localized: "Uses Extend over USB or Home Wi-Fi, and Replace Main when connecting remotely.")
    }
  }

  private var scaleText: String {
    guard let cfg = model.config else { return "–" }
    return Formatting.scale(client?.virtualDisplayScaleOverride ?? cfg.virtualDisplayScale)
  }

  private var encodingText: String {
    model.config.map { Formatting.encoding(hevcMode: $0.hevcMode) } ?? "–"
  }

  private var connectionsText: String {
    guard let cfg = model.config else { return "–" }
    var parts: [String] = []
    if cfg.usbWiredStreaming { parts.append("USB") }
    parts.append(String(localized: "LAN"))
    if cfg.ipv6Enabled { parts.append("IPv6") }
    return parts.joined(separator: " · ")
  }

  var body: some View {
    HomeConsole {
      VStack(spacing: 0) {
        Spacer(minLength: 20)
        ArrangementDiagram(
          mode: client?.virtualDisplayLayout == "exclusive" ? .replace : .extend,
          size: .large,
          edge: client.map { model.displayEdge(for: $0.uuid) } ?? .right,
          physicalLabel: model.displayLayout.primaryPhysicalNode?.label,
          clientLabel: client?.name ?? "iPad",
          standby: true
        )
        Spacer(minLength: 16)
        caption
      }
    } panel: {
      DevicesPanel(model: model, selected: client)
    } strip: {
      Divider()
      HStack(spacing: 0) {
        ConsoleFact(title: "UI Scale", value: scaleText) {
          if let client {
            model.showDevice(id: client.id)
          } else {
            openSettings(.display)
          }
        }
        Divider()
        ConsoleFact(title: "Video Encoding", value: encodingText) { openSettings(.display) }
        Divider()
        ConsoleFact(title: "Connections", value: connectionsText) { openSettings(.network) }
      }
      .fixedSize(horizontal: false, vertical: true)
    }
  }

  private var caption: some View {
    HStack(alignment: .bottom, spacing: 12) {
      VStack(alignment: .leading, spacing: 2) {
        HStack(spacing: 5) {
          Text(verbatim: lockedLayout ?? String(localized: "Desktop (Auto)"))
          if lockedLayout != nil {
            Image(systemName: "lock.fill")
              .font(.caption)
              .foregroundStyle(.secondary)
              .accessibilityLabel(Text("Layout Lock"))
          }
        }
        .font(.headline)
        Text(verbatim: layoutExplanation)
          .font(.caption)
          .foregroundStyle(localNetworkDenied ? AnyShapeStyle(.orange) : AnyShapeStyle(.secondary))
          .fixedSize(horizontal: false, vertical: true)
      }
      Spacer(minLength: 0)
      Button("Arrange Displays") { model.selectedPage = .displays }
        .controlSize(.small)
        .fixedSize()
    }
    .padding(14)
  }
}

/// The paired devices beside the stage. Picking one puts it on the stage.
struct DevicesPanel: View {
  let model: AppModel
  let selected: PairedClient?

  static let limit = 4

  /// The first few devices, always with the one on the stage.
  static func shown(of clients: [PairedClient], selected: PairedClient?) -> [PairedClient] {
    let first = Array(clients.prefix(limit))
    guard let selected, !first.contains(where: { $0.id == selected.id }) else { return first }
    return Array(first.dropLast()) + [selected]
  }

  var body: some View {
    if let selected {
      VStack(spacing: 0) {
        HStack {
          Text("Paired Devices")
            .font(.subheadline.weight(.semibold))
            .foregroundStyle(.secondary)
          Spacer()
          if model.clients.count > Self.limit {
            Button("View All") { model.selectedPage = .devices }
              .buttonStyle(.link)
              .font(.callout)
          }
        }
        .padding(.horizontal, 14)
        .padding(.top, 12)
        .padding(.bottom, 6)

        VStack(spacing: 2) {
          ForEach(Self.shown(of: model.clients, selected: selected)) { client in
            Button {
              model.selectedDeviceID = client.id
            } label: {
              DeviceRow(client: client)
            }
            .buttonStyle(HoverHighlightButtonStyle(selected: client.id == selected.id, cornerRadius: 8))
            .accessibilityAddTraits(client.id == selected.id ? .isSelected : [])
          }
        }
        .padding(.horizontal, 8)

        Spacer(minLength: 8)

        HStack {
          Button {
            model.openPairingFlow()
          } label: {
            Label("Pair Device…", systemImage: "plus")
          }
          .controlSize(.small)
          Spacer()
          Button("Device Settings") { model.showDevice(id: selected.id) }
            .buttonStyle(.link)
            .font(.callout)
        }
        .padding(14)
      }
    } else {
      VStack(spacing: 6) {
        Image(systemName: "ipad.and.iphone")
          .font(.system(size: 26, weight: .light))
          .foregroundStyle(.secondary)
          .accessibilityHidden(true)
        Text("No paired devices yet")
          .font(.headline)
        Text("Pair an iPad or Moonlight client to stream your Mac.")
          .font(.callout)
          .foregroundStyle(.secondary)
          .multilineTextAlignment(.center)
          .fixedSize(horizontal: false, vertical: true)
        Button("Pair Device…") { model.openPairingFlow() }
          .buttonStyle(.borderedProminent)
          .padding(.top, 8)
      }
      .padding(20)
      .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
  }
}

/// A paired device in a short list: its name, when it was last here or why it can't stream, and
/// the layout it is locked to.
struct DeviceRow: View {
  let client: PairedClient
  var showsChevron = false

  var body: some View {
    let status = status
    return HStack(spacing: 10) {
      Image(systemName: Formatting.deviceSymbol(for: client.name))
        .font(.system(size: 13, weight: .medium))
        .foregroundStyle(.secondary)
        .frame(width: 28, height: 28)
        .background(.quaternary.opacity(0.7), in: .rect(cornerRadius: 7))
        .accessibilityHidden(true)
      VStack(alignment: .leading, spacing: 1) {
        Text(verbatim: client.name.isEmpty ? client.uuid : client.name)
          .font(.callout.weight(.medium))
          .lineLimit(1)
        Text(verbatim: status.text)
          .font(.caption)
          .foregroundStyle(status.warning ? AnyShapeStyle(.orange) : AnyShapeStyle(.secondary))
          .lineLimit(1)
      }
      Spacer(minLength: 6)
      if let layout = Formatting.layout(client.virtualDisplayLayout) {
        Text(verbatim: layout)
          .font(.caption)
          .foregroundStyle(.secondary)
      }
      if showsChevron {
        Image(systemName: "chevron.right")
          .font(.caption2.weight(.semibold))
          .foregroundStyle(.tertiary)
          .accessibilityHidden(true)
      }
    }
    .padding(.horizontal, 8)
    .padding(.vertical, 5)
  }

  private var status: (text: String, warning: Bool) {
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
}

// MARK: - Paused

/// A client in the background: its virtual display is still on this Mac until it is removed here.
struct PausedConsole: View {
  let model: AppModel
  @State private var ending = false

  var body: some View {
    HomeConsole {
      ArrangementDiagram(
        mode: .of(appName: model.sessionStatus.appName),
        size: .large,
        physicalLabel: model.displayLayout.primaryPhysicalNode?.label
      )
      .padding(.vertical, 20)
    } panel: {
      VStack(alignment: .leading, spacing: 6) {
        Label("Session paused", systemImage: "pause.circle.fill")
          .font(.callout.weight(.semibold))
          .foregroundStyle(.orange)
        Text(verbatim: model.sessionStatus.appName.isEmpty ? "Desktop" : model.sessionStatus.appName)
          .font(.title3.weight(.semibold))
          .lineLimit(1)
        Text("Reconnect from VoidLink to resume, or remove the virtual display below.")
          .font(.callout)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
        Spacer(minLength: 12)
        Button {
          ending = true
          Task {
            await model.endPausedSession()
            ending = false
          }
        } label: {
          Text("End & Remove Display").frame(maxWidth: .infinity)
        }
        .disabled(ending)
      }
      .padding(14)
      .frame(maxWidth: .infinity, alignment: .leading)
    } strip: {
      EmptyView()
    }
  }
}

// MARK: - Streaming

/// A stream in progress: what is on the stage, who it goes to, how it runs, and what can be
/// changed while it does.
struct StreamConsole: View {
  let model: AppModel
  let streams: [ActiveSession]
  let stream: ActiveSession
  @Binding var selectedStreamID: String?
  @State private var disconnecting = false

  private var health: ConnectionHealth { model.health(of: stream) }

  private var mode: ArrangementDiagram.Mode {
    .of(layout: stream.layout, appName: stream.appName)
  }

  private var edge: DisplayEdge {
    guard let uuid = AppModel.clientUUID(for: stream, among: model.clients) else { return .right }
    return model.displayEdge(for: uuid)
  }

  private var layoutText: String {
    let layoutLabel = Formatting.layout(stream.layout)
    if !stream.appName.isEmpty {
      if let layoutLabel, !stream.appName.localizedCaseInsensitiveContains(layoutLabel) {
        return "\(stream.appName) · \(layoutLabel)"
      }
      return stream.appName
    }
    return layoutLabel ?? (mode == .replace ? String(localized: "Replace Main") : String(localized: "Extend"))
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

  private var scaleAndCodecText: String {
    var parts: [String] = []
    if stream.displayScale > 0 {
      parts.append("\(stream.displayScale)%")
    } else if let scale = model.config?.virtualDisplayScale {
      parts.append(scale < 0 ? String(localized: "Auto") : "\(max(scale, 100))%")
    }
    if !stream.codec.isEmpty {
      var codec = stream.codec
      if stream.hdr { codec += " HDR" }
      if stream.yuv444 { codec += " 4:4:4" }
      parts.append(codec)
    }
    return parts.isEmpty ? "–" : parts.joined(separator: " · ")
  }

  private var networkText: String {
    if !stream.clientAddress.isEmpty { return LinkProbe.plain(stream.clientAddress) }
    return Formatting.connectionPath(stream.connectionPath) ?? "–"
  }

  var body: some View {
    VStack(spacing: 12) {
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

      HomeConsole {
        ArrangementDiagram(
          mode: mode,
          size: .large,
          edge: edge,
          physicalLabel: model.displayLayout.primaryPhysicalNode?.label,
          clientLabel: stream.clientName.isEmpty ? "iPad" : stream.clientName
        )
        .padding(.vertical, 20)
      } panel: {
        panel
      } strip: {
        Divider()
        TelemetryChartsView(stream: stream, samples: model.samples[stream.uuid] ?? [])
        Divider()
        qualityRow
        Divider()
        LiveControlsBar(model: model, stream: stream)
      }
    }
  }

  private var panel: some View {
    VStack(alignment: .leading, spacing: 12) {
      HStack(spacing: 10) {
        Image(systemName: Formatting.deviceSymbol(for: stream.clientName))
          .font(.system(size: 15, weight: .medium))
          .foregroundStyle(.white)
          .frame(width: 34, height: 34)
          .background(Color.accentColor, in: .rect(cornerRadius: 9))
          .accessibilityHidden(true)
        VStack(alignment: .leading, spacing: 1) {
          Text(verbatim: stream.clientName.isEmpty ? stream.appName : stream.clientName)
            .font(.headline)
            .lineLimit(1)
            .help(stream.clientName)
          Text("Streaming for \(Formatting.duration(stream.uptimeSeconds))")
            .font(.caption)
            .foregroundStyle(.secondary)
        }
      }

      HStack(spacing: 6) {
        if let path = Formatting.connectionPath(stream.connectionPath) {
          Label(path, systemImage: Formatting.connectionSymbol(stream.connectionPath))
            .foregroundStyle(.secondary)
            .padding(.horizontal, 8)
            .padding(.vertical, 3)
            .background(.quaternary.opacity(0.65), in: .capsule)
        }
        if stream.micActive {
          Label("Mic Active", systemImage: "mic.fill")
            .foregroundStyle(.green)
            .padding(.horizontal, 8)
            .padding(.vertical, 3)
            .background(Color.green.opacity(0.14), in: .capsule)
        }
      }
      .font(.caption.weight(.medium))
      .lineLimit(1)

      VStack(spacing: 7) {
        detail(title: "App", layoutText)
        detail(title: "Video", videoText)
        detail(title: "Scale & Codec", scaleAndCodecText)
        detail(title: "Network", networkText)
      }

      Spacer(minLength: 0)

      Button {
        disconnecting = true
        Task {
          await model.disconnect(stream)
          disconnecting = false
        }
      } label: {
        Text("Disconnect").frame(maxWidth: .infinity)
      }
      .disabled(disconnecting)
    }
    .padding(14)
  }

  private func detail(title: LocalizedStringKey, _ value: String) -> some View {
    HStack(spacing: 12) {
      Text(title)
        .foregroundStyle(.secondary)
        .fixedSize()
      Spacer(minLength: 0)
      Text(verbatim: value)
        .fontWeight(.medium)
        .monospacedDigit()
        .lineLimit(1)
        .truncationMode(.middle)
        .help(value)
    }
    .font(.callout)
  }

  private var qualityRow: some View {
    HStack(spacing: 14) {
      if stream.frameIntervalJitterMs > 0 {
        let jitter = String(format: "%.1f ms", stream.frameIntervalJitterMs)
        Text("Host send jitter \(jitter)")
          .foregroundStyle(stream.frameIntervalJitterMs >= 6 ? AnyShapeStyle(.orange) : AnyShapeStyle(.secondary))
      }
      if health.isUnstable {
        Button {
          model.openDiagnostics(.doctor)
        } label: {
          Label(ConnectionHealth.title(path: stream.connectionPath), systemImage: "exclamationmark.triangle.fill")
            .fontWeight(.medium)
        }
        .buttonStyle(.plain)
        .foregroundStyle(.orange)
        .help("Find out where the connection breaks")
      }
      Spacer(minLength: 4)
      Text("Picture interruptions: \(health.recent) in the last minute, \(health.total) in all")
        .foregroundStyle(.secondary)
    }
    .font(.caption)
    .monospacedDigit()
    .padding(.horizontal, 14)
    .padding(.vertical, 8)
  }
}
