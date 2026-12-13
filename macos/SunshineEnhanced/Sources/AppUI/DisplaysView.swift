import HostKit
import SwiftUI

/// How a device's streams arrange the displays over each kind of connection.
enum LayoutPlan {
  /// The kinds of connection, as the service names them.
  static let paths = ["usb", "neighbor", "router"]

  /// The layout Desktop (Auto) gives: the one the device is locked to or, without that, Extend
  /// nearby and Replace Main from afar. Home Wi-Fi counts as far without Local Network access.
  static func layout(over path: String, lockedTo lock: String, localNetworkDenied: Bool) -> String {
    if isLocked(lock) { return lock }
    return path == "router" || (path == "neighbor" && localNetworkDenied) ? "exclusive" : "extended"
  }

  static func isLocked(_ layout: String) -> Bool { layout == "extended" || layout == "exclusive" }
}

/// The displays: where a device's goes and how that depends on the connection, every device's
/// virtual display, this Mac's own displays, and the defaults.
struct DisplaysView: View {
  let model: AppModel
  @Environment(\.openSettings) private var openSettings
  /// The connection to preview. Without one, the stage shows the stream in progress or, when
  /// there is none, USB.
  @State private var previewPath: String?
  @State private var saving = false

  private var client: PairedClient? {
    model.clients.first { $0.id == model.selectedDeviceID } ?? model.clients.first
  }

  private func stream(of client: PairedClient?) -> ActiveSession? {
    guard let client else { return nil }
    return model.streams.first { AppModel.clientUUID(for: $0, among: model.clients) == client.uuid }
  }

  private var lock: String { client?.virtualDisplayLayout ?? "" }
  private var localNetworkDenied: Bool { model.permissions.localNetwork == .denied }

  /// The stream on the stage, unless the user is looking at another connection.
  private var shownStream: ActiveSession? { previewPath == nil ? stream(of: client) : nil }

  private var shownLayout: String {
    if let shownStream {
      return ArrangementDiagram.Mode.of(layout: shownStream.layout, appName: shownStream.appName) == .replace
        ? "exclusive" : "extended"
    }
    return layout(over: previewPath ?? "usb")
  }

  private func layout(over path: String) -> String {
    LayoutPlan.layout(over: path, lockedTo: lock, localNetworkDenied: localNetworkDenied)
  }

  private var edge: DisplayEdge {
    client.map { model.displayEdge(for: $0.uuid) } ?? .right
  }

  private var canArrange: Bool {
    model.phase == .running && model.hostLoaded && client != nil &&
      model.displayLayout.primaryPhysicalNode != nil && !saving
  }

  private func save(_ newEdge: DisplayEdge) {
    guard let client, canArrange, edge != newEdge else { return }
    saving = true
    Task {
      await model.setClientDisplayEdge(client.uuid, edge: newEdge)
      saving = false
    }
  }

  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 14) {
        PageHeading(title: "Displays") {}

        SurfaceCard(padding: 0) {
          HStack(spacing: 0) {
            stage
            Divider()
            connectionPanel
              .frame(width: 292)
              .frame(maxHeight: .infinity, alignment: .top)
          }
          .fixedSize(horizontal: false, vertical: true)
        }
        .clipShape(.rect(cornerRadius: 14))

        virtualDisplays

        HStack(alignment: .top, spacing: 12) {
          macDisplays
          defaults
        }
        .fixedSize(horizontal: false, vertical: true)
      }
      .padding(24)
      .frame(maxWidth: 1080)
      .frame(maxWidth: .infinity)
    }
    .onChange(of: client?.id) { previewPath = nil }
  }

  // MARK: - Stage

  private var stage: some View {
    VStack(spacing: 0) {
      Spacer(minLength: 0)
      ArrangementDiagram(
        mode: shownLayout == "exclusive" ? .replace : .extend, edge: edge,
        physicalLabel: model.displayLayout.primaryPhysicalNode?.label,
        clientLabel: client?.name ?? "iPad", onMove: canArrange ? { edge in save(edge) } : nil
      )
      Spacer(minLength: 0)
      HStack(spacing: 10) {
        Text(verbatim: stageHint)
          .font(.caption)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
        Spacer(minLength: 4)
        Picker("Display Position", selection: Binding<DisplayEdge>(get: { edge }, set: { save($0) })) {
          ForEach(DisplayEdge.allCases) { Text(verbatim: $0.title).tag($0) }
        }
        .pickerStyle(.segmented)
        .labelsHidden()
        .fixedSize()
        .disabled(!canArrange || shownLayout == "exclusive")
      }
      .padding(12)
    }
    .frame(maxWidth: .infinity, minHeight: 206, maxHeight: .infinity)
    .background {
      LinearGradient(colors: [Color.accentColor.opacity(0.11), Color.accentColor.opacity(0.03)],
                     startPoint: .top, endPoint: .bottom)
    }
  }

  private var stageHint: String {
    if client == nil { return String(localized: "Pair a device to arrange its display.") }
    if model.displayLayout.primaryPhysicalNode == nil {
      return String(localized: "No physical display found to anchor the layout.")
    }
    if shownLayout == "exclusive" { return String(localized: "Only Extend has a position.") }
    return String(localized: "Drag the tablet or choose a side. Saved for this device.")
  }

  // MARK: - Connections

  private var connectionPanel: some View {
    VStack(alignment: .leading, spacing: 0) {
      if let stream = stream(of: client) {
        connectionRow(title: String(localized: "Streaming now"), symbol: "dot.radiowaves.left.and.right",
                      layout: Formatting.layout(stream.layout) ?? "–", live: true, selected: previewPath == nil) {
          previewPath = nil
        }
        .padding(.horizontal, 8)
        .padding(.top, 8)
      }

      Group {
        if let layout = LayoutPlan.isLocked(lock) ? Formatting.layout(lock) : nil {
          Label("Locked to \(layout)", systemImage: "lock.fill")
        } else {
          Text("Desktop (Auto) by Connection")
        }
      }
      .font(.subheadline.weight(.semibold))
      .foregroundStyle(.secondary)
      .padding(.horizontal, 14)
      .padding(.top, 12)
      .padding(.bottom, 6)

      VStack(spacing: 2) {
        ForEach(LayoutPlan.paths, id: \.self) { path in
          let shown = previewPath ?? (stream(of: client) == nil ? "usb" : nil)
          connectionRow(title: Formatting.connectionPath(path) ?? path, symbol: Formatting.connectionSymbol(path),
                        layout: Formatting.layout(layout(over: path)) ?? "", warning: isRemoteByMistake(path),
                        selected: shown == path) {
            previewPath = path
          }
        }
      }
      .padding(.horizontal, 8)

      Spacer(minLength: 10)

      VStack(alignment: .leading, spacing: 8) {
        if localNetworkDenied, !LayoutPlan.isLocked(lock) {
          Text("Local Network is not allowed: Home Wi-Fi is treated as remote and uses Replace Main.")
            .foregroundStyle(.orange)
          Button("Open Settings…") { MacPrivacyPane.localNetwork.open() }
            .controlSize(.small)
        } else {
          Text(verbatim: Formatting.layoutDetail(shownLayout) ?? "")
            .foregroundStyle(.secondary)
        }
        if missesDesktops {
          Button("Some desktops were removed. Restore them in Apps.") { model.selectedPage = .apps }
            .buttonStyle(.link)
        }
      }
      .font(.caption)
      .fixedSize(horizontal: false, vertical: true)
      .padding(.horizontal, 14)
      .padding(.bottom, 12)
    }
  }

  private var missesDesktops: Bool {
    model.appsLoaded && !(model.hasSystemDesktop && model.hasExtendDesktop && model.hasReplaceDesktop)
  }

  private func isRemoteByMistake(_ path: String) -> Bool {
    path == "neighbor" && localNetworkDenied && !LayoutPlan.isLocked(lock)
  }

  private func connectionRow(title: String, symbol: String, layout: String, warning: Bool = false, live: Bool = false,
                             selected: Bool, action: @escaping () -> Void) -> some View {
    Button(action: action) {
      HStack(spacing: 8) {
        Image(systemName: symbol)
          .foregroundStyle(live ? AnyShapeStyle(.green) : AnyShapeStyle(.secondary))
          .frame(width: 22)
          .accessibilityHidden(true)
        Text(verbatim: title)
        Spacer(minLength: 8)
        Text(verbatim: layout)
          .foregroundStyle(warning ? AnyShapeStyle(.orange) : AnyShapeStyle(.secondary))
      }
      .font(.callout)
      .padding(.horizontal, 8)
      .padding(.vertical, 6)
    }
    .buttonStyle(HoverHighlightButtonStyle(selected: selected, cornerRadius: 7))
    .accessibilityAddTraits(selected ? .isSelected : [])
  }

  // MARK: - Tables

  private var virtualDisplays: some View {
    SurfaceCard(padding: 0) {
      HStack(spacing: 12) {
        Text("Virtual Displays")
          .frame(maxWidth: .infinity, alignment: .leading)
        Text("Position").frame(width: Column.position, alignment: .leading)
        Text("Layout").frame(width: Column.layout, alignment: .leading)
        Text("Resolution").frame(width: Column.resolution, alignment: .leading)
        Text("UI Scale").frame(width: Column.scale, alignment: .leading)
        Color.clear.frame(width: Column.open, height: 1)
      }
      .font(.caption.weight(.medium))
      .foregroundStyle(.secondary)
      .padding(.horizontal, 14)
      .padding(.vertical, 8)
      Divider()
      if model.clients.isEmpty {
        HStack {
          Text("No paired devices yet")
            .foregroundStyle(.secondary)
          Spacer()
          Button("Pair Device…") { model.openPairingFlow() }
            .disabled(model.phase != .running)
        }
        .font(.callout)
        .padding(14)
      } else {
        VStack(spacing: 2) {
          ForEach(model.clients) { device in
            VirtualDisplayRow(
              client: device, stream: stream(of: device), edge: model.displayEdge(for: device.uuid),
              defaultScale: model.config?.virtualDisplayScale, selected: device.id == client?.id,
              select: { model.selectedDeviceID = device.id }, open: { model.showDevice(id: device.id) }
            )
          }
        }
        .padding(4)
      }
    }
  }

  private var macDisplays: some View {
    SurfaceCard(padding: 0, fillHeight: true) {
      cardTitle { Text("This Mac's Displays") }
      let displays = model.displayLayout.physicalNodes
      if displays.isEmpty {
        Group {
          if model.phase == .running {
            Text("No physical display is connected.")
          } else {
            Text("Check that the service is running.")
          }
        }
        .font(.callout)
        .foregroundStyle(.secondary)
        .padding(.horizontal, 14)
        .padding(.bottom, 12)
      }
      ForEach(displays) { display in
        fact {
          HStack(spacing: 6) {
            Text(verbatim: display.label)
              .lineLimit(1)
            if display.primary, displays.count > 1 {
              Text("Main")
                .font(.caption2.weight(.medium))
                .foregroundStyle(.secondary)
                .padding(.horizontal, 5)
                .padding(.vertical, 1)
                .background(.quaternary, in: .capsule)
            }
          }
        } value: {
          if macDisplaysAreOff {
            Text("Off for the stream")
          } else if let mode = display.mode {
            Text(verbatim: Formatting.mode(width: mode.width, height: mode.height, refresh: Double(mode.refreshHz)))
          }
        }
      }
      Spacer(minLength: 8)
    }
  }

  /// A stream that replaces the main display turns this Mac's own off.
  private var macDisplaysAreOff: Bool {
    model.streams.contains { $0.layout.lowercased() == "exclusive" }
  }

  private var defaults: some View {
    SurfaceCard(padding: 0, fillHeight: true) {
      cardTitle {
        Text("Defaults")
      } trailing: {
        Button("Display Settings…") {
          model.selectedSettingsTab = .display
          openSettings()
        }
        .buttonStyle(.link)
        .font(.callout)
      }
      if let config = model.config {
        fact { Text("UI Scale") } value: { Text(verbatim: Formatting.scale(config.virtualDisplayScale)) }
        fact { Text("Keep Display While Paused") } value: {
          if !config.keepVirtualDisplayWhilePaused {
            Text("Off")
          } else if config.pausedVirtualDisplayTimeoutSecs == 0 {
            Text("No time limit")
          } else {
            let limit = Formatting.duration(Double(config.pausedVirtualDisplayTimeoutSecs))
            Text("Up to \(limit)")
          }
        }
        fact { Text("Video Encoding") } value: { Text(verbatim: Formatting.encoding(hevcMode: config.hevcMode)) }
      } else {
        Text("Check that the service is running.")
          .font(.callout)
          .foregroundStyle(.secondary)
          .padding(.horizontal, 14)
      }
      Spacer(minLength: 8)
    }
  }

  private func cardTitle(@ViewBuilder title: () -> some View,
                         @ViewBuilder trailing: () -> some View = { EmptyView() }) -> some View {
    HStack {
      title()
        .font(.subheadline.weight(.semibold))
        .foregroundStyle(.secondary)
      Spacer(minLength: 8)
      trailing()
    }
    .frame(minHeight: 18)
    .padding(.horizontal, 14)
    .padding(.top, 11)
    .padding(.bottom, 4)
  }

  private func fact(@ViewBuilder title: () -> some View, @ViewBuilder value: () -> some View) -> some View {
    HStack(spacing: 10) {
      title()
      Spacer(minLength: 8)
      value()
        .foregroundStyle(.secondary)
        .monospacedDigit()
        .lineLimit(1)
    }
    .font(.callout)
    .padding(.horizontal, 14)
    .padding(.vertical, 5)
  }
}

/// The widths the header and the rows of the virtual displays share.
private enum Column {
  static let position: CGFloat = 56
  static let layout: CGFloat = 96
  static let resolution: CGFloat = 176
  static let scale: CGFloat = 108
  static let open: CGFloat = 16
}

extension DisplayEdge {
  /// The side of the main display.
  var title: String {
    switch self {
    case .left: String(localized: "Left")
    case .right: String(localized: "Right")
    case .above: String(localized: "Above")
    case .below: String(localized: "Below")
    }
  }
}

/// One device's virtual display: what it streams with now or, without a stream, what it will get.
private struct VirtualDisplayRow: View {
  let client: PairedClient
  let stream: ActiveSession?
  let edge: DisplayEdge
  let defaultScale: Int?
  let selected: Bool
  let select: () -> Void
  let open: () -> Void

  private var locked: Bool { LayoutPlan.isLocked(client.virtualDisplayLayout) }

  private var layout: String {
    if let stream, let live = Formatting.layout(stream.layout) { return live }
    return Formatting.layout(locked ? client.virtualDisplayLayout : "") ?? String(localized: "Unset")
  }

  private var resolution: String {
    if let stream { return Formatting.mode(width: stream.width, height: stream.height, refresh: Double(stream.targetFps)) }
    guard let mode = client.displayModeOverride else { return String(localized: "Match Device") }
    return Formatting.mode(width: mode.width, height: mode.height, refresh: mode.refreshRate)
  }

  private var scale: String {
    if let stream, stream.displayScale > 0 { return Formatting.scale(stream.displayScale) }
    if let own = client.virtualDisplayScaleOverride { return Formatting.scale(own) }
    guard let defaultScale else { return "–" }
    let value = Formatting.scale(defaultScale)
    return String(localized: "Default (\(value))")
  }

  var body: some View {
    HStack(spacing: 12) {
      Button(action: select) {
        HStack(spacing: 12) {
          HStack(spacing: 8) {
            Image(systemName: Formatting.deviceSymbol(for: client.name))
              .foregroundStyle(stream == nil ? AnyShapeStyle(.secondary) : AnyShapeStyle(Color.accentColor))
              .frame(width: 20)
              .accessibilityHidden(true)
            Text(verbatim: client.displayName)
              .fontWeight(.medium)
              .lineLimit(1)
            if stream != nil {
              Circle().fill(.green).frame(width: 7, height: 7)
                .accessibilityLabel(Text("Streaming now"))
                .help("Streaming now")
            }
          }
          .frame(maxWidth: .infinity, alignment: .leading)
          Text(verbatim: edge.title).frame(width: Column.position, alignment: .leading)
          HStack(spacing: 4) {
            Text(verbatim: layout)
            if locked {
              Image(systemName: "lock.fill")
                .font(.caption2)
                .accessibilityLabel(Text("Layout Lock"))
            }
          }
          .frame(width: Column.layout, alignment: .leading)
          Text(verbatim: resolution)
            .monospacedDigit()
            .frame(width: Column.resolution, alignment: .leading)
          Text(verbatim: scale)
            .monospacedDigit()
            .frame(width: Column.scale, alignment: .leading)
        }
        .lineLimit(1)
        .foregroundStyle(.primary)
        .contentShape(.rect)
      }
      .buttonStyle(.plain)
      .accessibilityAddTraits(selected ? .isSelected : [])
      Button(action: open) {
        Image(systemName: "slider.horizontal.3")
          .foregroundStyle(.secondary)
      }
      .buttonStyle(.borderless)
      .frame(width: Column.open)
      .help("Device Settings")
      .accessibilityLabel(Text("Device Settings"))
    }
    .font(.callout)
    .padding(.horizontal, 10)
    .padding(.vertical, 7)
    .background(Color.primary.opacity(selected ? 0.08 : 0), in: .rect(cornerRadius: 8))
  }
}

extension AppEntry {
  /// Match restoreSystemApp in confighttp.cpp. The main entry keeps its identity
  /// even if the user changes its layout or adds a launch command.
  var isSystemDesktop: Bool {
    name == "Desktop" || name == "桌面" ||
      (cmd.isEmpty && detached.isEmpty && virtualDisplayLayout == "automatic")
  }

  var desktopMode: String? {
    guard cmd.isEmpty, detached.isEmpty else { return nil }
    if let layout = virtualDisplayLayout, !layout.isEmpty { return layout }
    if name == "Desktop" || name == "桌面" { return "automatic" }
    if name.contains("Extend") || name.contains("扩展") { return "extended" }
    if name.contains("Replace") || name.contains("替换") { return "exclusive" }
    return nil
  }
}
