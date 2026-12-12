import HostKit
import SwiftUI

/// The preview never writes a layout lock. Only the position controls persist an edge.
struct DisplaysView: View {
  let model: AppModel
  @Environment(\.openSettings) private var openSettings
  @State private var mode = "automatic"
  @State private var path = "usb"
  @State private var saving = false

  private var client: PairedClient? {
    model.clients.first { $0.id == model.selectedDeviceID } ?? model.clients.first
  }

  private var active: ActiveSession? {
    guard let client else { return nil }
    return model.streams.first { AppModel.clientUUID(for: $0, among: model.clients) == client.uuid }
  }

  private var edge: DisplayEdge {
    client.map { model.displayEdge(for: $0.uuid) } ?? .right
  }

  private var canArrange: Bool {
    model.phase == .running && model.hostLoaded && client != nil &&
      model.displayLayout.primaryPhysicalNode != nil && !saving
  }

  private var locked: Bool {
    client?.virtualDisplayLayout == "extended" || client?.virtualDisplayLayout == "exclusive"
  }

  private var denied: Bool {
    mode == "automatic" && model.permissions.localNetwork == .denied
  }

  private var preview: ArrangementDiagram.Mode {
    if mode != "automatic" { return mode == "extended" ? .extend : .replace }
    return path == "router" || (path == "neighbor" && denied) ? .replace : .extend
  }

  private var modeDescription: String {
    switch mode {
    case "extended": String(localized: "Adds the iPad beside your Mac display so you can drag windows across.")
    case "exclusive": String(localized: "Turns off physical displays and moves the menu bar and Dock onto the iPad.")
    default: denied
      ? String(localized: "Local Network is not allowed: Home Wi-Fi is treated as remote and uses Replace Main.")
      : String(localized: "Uses Extend over USB or Home Wi-Fi, and Replace Main when connecting remotely.")
    }
  }

  private func save(_ newEdge: DisplayEdge) {
    guard let client, canArrange, edge != newEdge else { return }
    saving = true
    Task {
      await model.setClientDisplayEdge(client.uuid, edge: newEdge)
      saving = false
    }
  }

  private var previewPanel: some View {
    HStack(spacing: 24) {
      ArrangementDiagram(
        mode: preview, edge: edge, physicalLabel: model.displayLayout.primaryPhysicalNode?.label,
        clientLabel: client?.name ?? "iPad", onMove: canArrange ? { edge in save(edge) } : nil
      )
      .frame(minWidth: 320, maxWidth: .infinity, minHeight: 236)
      .background(Color.accentColor.opacity(0.045), in: .rect(cornerRadius: 12))

      VStack(alignment: .leading, spacing: 12) {
        Label("Mode Preview", systemImage: "eye").font(.headline)
        Picker("Display Layout", selection: $mode) {
          Text("Desktop (Auto)").tag("automatic")
          Text("Extend").tag("extended")
          Text("Replace Main").tag("exclusive")
        }
        .pickerStyle(.segmented).labelsHidden()
        if mode == "automatic" {
          Picker("Preview Path", selection: $path) {
            Text("USB Wired").tag("usb")
            Text("Home Wi-Fi").tag("neighbor")
            Text("Remote").tag("router")
          }
          .pickerStyle(.segmented).controlSize(.small)
        }
        Text(verbatim: modeDescription)
          .font(.callout)
          .foregroundStyle(denied ? AnyShapeStyle(.orange) : AnyShapeStyle(.secondary))
          .fixedSize(horizontal: false, vertical: true)
        if denied {
          Button("Open Settings…") { MacPrivacyPane.localNetwork.open() }
        }
        if model.appsLoaded && !model.apps.contains(where: { $0.desktopMode == mode }) {
          Button { model.selectedPage = .apps } label: {
            Label("Not in apps.json", systemImage: "exclamationmark.triangle")
          }.buttonStyle(.link)
        }
        Text("Preview only. Choose a desktop on the client to start streaming.")
          .font(.caption).foregroundStyle(.secondary)
      }
      .frame(minWidth: 370, maxWidth: .infinity, alignment: .leading)
    }
  }

  @ViewBuilder private var positionPanel: some View {
    if let client {
      HStack(spacing: 12) {
        VStack(alignment: .leading, spacing: 4) {
          Text("Extend Display Position").font(.headline)
          Group {
            if preview == .replace {
              Text("Choose Extend in the preview to arrange your displays.")
            } else if !canArrange && !saving {
              Text("No physical display found to anchor the layout.")
            } else {
              Text("Drag the tablet or choose a side. Saved for this device.")
            }
          }.font(.caption).foregroundStyle(.secondary)
        }
        Spacer()
        if saving { ProgressView().controlSize(.small) }
        Picker("Display Position", selection: Binding<DisplayEdge>(get: { edge }, set: { save($0) })) {
          Text("Left").tag(DisplayEdge.left)
          Text("Right").tag(DisplayEdge.right)
          Text("Above").tag(DisplayEdge.above)
          Text("Below").tag(DisplayEdge.below)
        }
        .pickerStyle(.segmented).labelsHidden().fixedSize()
        .disabled(!canArrange || preview != .extend)
      }
      HStack(spacing: 10) {
        if let active {
          Label("Active Stream", systemImage: "dot.radiowaves.left.and.right")
            .foregroundStyle(.tint)
          Text(verbatim: [Formatting.layout(active.layout), Formatting.connectionPath(active.connectionPath)]
            .compactMap { $0 }.joined(separator: " · "))
        }
        if locked {
          Label("Layout Lock", systemImage: "lock.fill")
          Text(verbatim: Formatting.layout(client.virtualDisplayLayout) ?? "")
            .fontWeight(.semibold)
          Text("Overrides the client’s choice.").foregroundStyle(.secondary)
        } else {
          Text("Follows the Desktop entry chosen in VoidLink.").foregroundStyle(.secondary)
        }
        Spacer()
        Button("Devices") { model.showDevice(id: client.id) }.buttonStyle(.link)
      }
      .font(.callout)
    } else {
      Button("Pair Device…") { model.openPairingFlow() }.disabled(model.phase != .running)
    }
  }

  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 16) {
        PageHeading(title: "Displays") {
          if let client {
            Picker("Device", selection: Binding(
              get: { client.id }, set: { model.selectedDeviceID = $0 }
            )) {
              ForEach(model.clients) { item in
                Text(verbatim: item.name.isEmpty ? item.uuid : item.name).tag(item.id)
              }
            }
            .frame(maxWidth: 240, alignment: .trailing)
            .disabled(saving)
          }
          Button("Display Settings…") {
            model.selectedSettingsTab = .display
            openSettings()
          }
        }

        SurfaceCard(padding: 18) {
          VStack(alignment: .leading, spacing: 16) {
            previewPanel
            Divider()

            positionPanel
          }
        }
      }
      .padding(.horizontal, 24).padding(.vertical, 20)
    }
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
