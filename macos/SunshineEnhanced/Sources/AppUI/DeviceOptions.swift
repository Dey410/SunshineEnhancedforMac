import HostKit
import SwiftUI

extension PairedClient {
  var displayName: String { name.isEmpty ? uuid : name }
}

/// The options devices can share. Each device keeps its name, access switch and commands to itself,
/// as `shared_client_options.h` has it for the service.
enum DeviceOption: CaseIterable {
  case scale, resolution, layout, sdr, touch, keyboard, clipboard, launch, sleep

  var title: String {
    switch self {
    case .scale: String(localized: "UI Scale")
    case .resolution: String(localized: "Display Resolution")
    case .layout: String(localized: "Layout Lock")
    case .sdr: String(localized: "10-bit SDR for HDR")
    case .touch: String(localized: "Touch & Apple Pencil")
    case .keyboard: String(localized: "Keyboard & Mouse")
    case .clipboard: String(localized: "Clipboard Sync")
    case .launch: String(localized: "Start New Streams")
    case .sleep: String(localized: "Allow Putting Mac to Sleep")
    }
  }

  /// The permission behind the option. Taking one away ends the device's stream.
  var permission: ClientPermissions? {
    switch self {
    case .touch: .touchAndPen
    case .keyboard: .keyboardAndMouse
    case .clipboard: .clipboard
    case .launch: .launch
    default: nil
    }
  }

  private func isSame(_ a: PairedClient, _ b: PairedClient) -> Bool {
    switch self {
    case .scale: return a.virtualDisplayScaleOverride == b.virtualDisplayScaleOverride
    case .resolution: return a.displayMode == b.displayMode
    case .layout: return a.virtualDisplayLayout == b.virtualDisplayLayout
    case .sdr: return a.prefer10BitSdr == b.prefer10BitSdr
    case .sleep: return a.allowSleep == b.allowSleep
    case .touch, .keyboard, .clipboard, .launch:
      guard let permission, a.perm != 0, b.perm != 0 else { return true }
      return a.permissions.intersection(permission) == b.permissions.intersection(permission)
    }
  }

  /// What sharing `source`'s options changes on another device.
  static func changes(to device: PairedClient, from source: PairedClient) -> [DeviceOption] {
    allCases.filter { !$0.isSame(device, source) }
  }

  /// Whether a device that is streaming would lose a permission, which ends its stream.
  static func endsStream(of device: PairedClient, from source: PairedClient) -> Bool {
    guard device.connected, device.perm != 0, source.perm != 0 else { return false }
    return allCases.compactMap(\.permission).contains {
      !device.permissions.intersection($0).subtracting(source.permissions).isEmpty
    }
  }

  /// What turning sharing on overwrites, a line for each device, or nil if nothing changes.
  static func sharingWarning(from source: PairedClient, among devices: [PairedClient]) -> String? {
    let others = devices.filter { $0.id != source.id }
    let separator = String(localized: ", ")
    var lines: [String] = others.compactMap { device in
      let options = changes(to: device, from: source)
      guard !options.isEmpty else { return nil }
      let names = options.map(\.title).joined(separator: separator)
      return String(localized: "\(device.displayName) changes: \(names)")
    }
    guard !lines.isEmpty else { return nil }
    let ended = others.filter { endsStream(of: $0, from: source) }.map(\.displayName)
    if !ended.isEmpty {
      let names = ended.joined(separator: separator)
      lines.append(String(localized: "The stream to \(names) ends, because it loses a permission."))
    }
    return lines.joined(separator: "\n")
  }
}

/// The options of one device, or of all of them while they are shared.
struct DeviceOptionsSection: View {
  let model: AppModel
  let client: PairedClient

  @State private var sharingWarning: String?
  @State private var confirmingFullAccess = false

  private static let scalePresets = [100, 125, 150, 175, 200, 250, 300]

  private var shared: Bool { model.sharesClientOptions == true }
  /// Whether taking a permission away here ends a stream.
  private var streaming: Bool { shared ? model.clients.contains(where: \.connected) : client.connected }

  private var defaultScaleLabel: String {
    let scale = model.config?.virtualDisplayScale ?? -1
    return scale < 0 ? String(localized: "Auto") : "\(max(scale, 100))%"
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 10) {
      Group {
        if shared {
          Text("Options for All Devices")
        } else {
          Text("Options for \(client.displayName)")
        }
      }
      .font(.headline)
      .lineLimit(1)
      .padding(.horizontal, 2)

      if model.sharesClientOptions != nil {
        sharingRow
      }
      if client.permissions.isViewOnly {
        viewOnlyBanner
      }
      HStack(alignment: .top, spacing: 12) {
        displayCard
        permissionCard
      }
      .fixedSize(horizontal: false, vertical: true)
    }
    .disabled(model.phase != .running)
    .alert("Use the options of \(client.displayName) for all devices?", isPresented: Binding(
      get: { sharingWarning != nil }, set: { if !$0 { sharingWarning = nil } }
    ), presenting: sharingWarning) { _ in
      Button("Cancel", role: .cancel) {}
      Button("Use for All") { share(true) }
    } message: { warning in
      Text(verbatim: warning)
    }
  }

  // MARK: - Sharing

  private var sharingRow: some View {
    HStack(spacing: 12) {
      Image(systemName: "ipad.and.iphone")
        .font(.system(size: 17))
        .foregroundStyle(shared ? Color.accentColor : .secondary)
        .frame(width: 28)
        .accessibilityHidden(true)
      VStack(alignment: .leading, spacing: 2) {
        Text("Same Options for All Devices")
          .font(.callout.weight(.medium))
        Group {
          if !shared {
            Text("Turn on to give this device's options to all others, and to new ones as they pair.")
          } else if model.clients.count > 1 {
            Text("A change here applies to all \(model.clients.count) devices, and to new ones as they pair.")
          } else {
            Text("New devices get these options as they pair.")
          }
        }
        .font(.caption)
        .foregroundStyle(.secondary)
        .fixedSize(horizontal: false, vertical: true)
      }
      Spacer(minLength: 8)
      Toggle("Same Options for All Devices", isOn: Binding(
        get: { shared },
        set: { on in
          if on, let warning = DeviceOption.sharingWarning(from: client, among: model.clients) {
            sharingWarning = warning
          } else {
            share(on)
          }
        }
      ))
      .toggleStyle(.switch)
      .labelsHidden()
    }
    .padding(14)
    .background(shared ? Color.accentColor.opacity(0.10) : Color(nsColor: .controlBackgroundColor), in: .rect(cornerRadius: 14))
    .overlay(
      RoundedRectangle(cornerRadius: 14)
        .strokeBorder(shared ? Color.accentColor.opacity(0.35) : Color(nsColor: .separatorColor).opacity(0.6), lineWidth: 0.5)
    )
  }

  private func share(_ on: Bool) {
    Task { await model.setSharesClientOptions(on, from: client) }
  }

  private var viewOnlyBanner: some View {
    HStack(spacing: 12) {
      Image(systemName: "eye.fill")
        .foregroundStyle(.orange)
        .frame(width: 28)
        .accessibilityHidden(true)
      VStack(alignment: .leading, spacing: 2) {
        Text("View-only device")
          .font(.callout.weight(.semibold))
        Text("This device can view the screen, but touch and keyboard input are disabled.")
          .font(.caption)
          .foregroundStyle(.secondary)
      }
      Spacer(minLength: 8)
      Button("Allow All") { confirmingFullAccess = true }
        .confirmationDialog("Grant all permissions?", isPresented: $confirmingFullAccess) {
          Button("Allow All", role: .destructive) { Task { await model.allowAllPermissions(client) } }
          Button("Cancel", role: .cancel) {}
        } message: {
          Text("This also enables file transfers and server commands for this device.")
        }
    }
    .padding(14)
    .background(Color.orange.opacity(0.10), in: .rect(cornerRadius: 14))
    .overlay(RoundedRectangle(cornerRadius: 14).strokeBorder(Color.orange.opacity(0.28), lineWidth: 0.75))
  }

  // MARK: - Display

  private var displayCard: some View {
    SurfaceCard(padding: 0, fillHeight: true) {
      cardTitle {
        Text("Display")
      } trailing: {
        Button("Desktop Arrangement") { model.selectedPage = .displays }
          .buttonStyle(.link)
          .font(.callout)
      }

      row(.scale) {
        // -2 stands for the default.
        Picker("UI Scale", selection: Binding(
          get: { client.virtualDisplayScaleOverride ?? -2 },
          set: { percent in Task { await model.setClientScale(client, percent: percent == -2 ? nil : percent) } }
        )) {
          Text("Use Default (\(defaultScaleLabel))").tag(-2)
          Divider()
          Text("Auto").tag(-1)
          ForEach(Self.scalePresets, id: \.self) { Text(verbatim: "\($0)%").tag($0) }
          if let custom = client.virtualDisplayScaleOverride, custom >= 0, !Self.scalePresets.contains(custom) {
            Text(verbatim: "\(custom)%").tag(custom)
          }
        }
        .labelsHidden()
        .fixedSize()
      }
      divider
      DisplayModeRows(model: model, client: client)
        .id(client.uuid)
      divider
      row(.layout, caption: layoutCaption) {
        Picker("Layout Lock", selection: Binding(
          get: { ["extended", "exclusive"].contains(client.virtualDisplayLayout) ? client.virtualDisplayLayout : "" },
          set: { layout in Task { await model.setClientLayout(client, layout: layout) } }
        )) {
          Text("Unset").tag("")
          Text("Extend").tag("extended")
          Text("Replace Main").tag("exclusive")
        }
        .labelsHidden()
        .fixedSize()
      }
      divider
      toggleRow(.sdr, caption: String(localized: "Serves HDR requests as 10-bit SDR to avoid washed-out colors on SDR screens."),
                isOn: client.prefer10BitSdr) { await model.setClientPrefer10BitSdr(client, enabled: $0) }
    }
  }

  private var layoutCaption: String {
    switch client.virtualDisplayLayout {
    case "extended": String(localized: "Always extends, whichever Desktop entry VoidLink opens.")
    case "exclusive": String(localized: "Always replaces the main display, whichever Desktop entry VoidLink opens.")
    default: String(localized: "Follows the Desktop entry chosen in VoidLink.")
    }
  }

  // MARK: - Permissions

  private var permissionCard: some View {
    SurfaceCard(padding: 0, fillHeight: true) {
      cardTitle {
        Text("Input & Permissions")
      } trailing: {
        EmptyView()
      }
      permissionRow(.touch)
      divider
      permissionRow(.keyboard)
      divider
      permissionRow(.clipboard)
      divider
      permissionRow(.launch, caption: String(localized: "Allows launching a new stream when no session is running."))
      divider
      toggleRow(.sleep, isOn: client.allowSleep) { await model.setClientAllowSleep(client, allowed: $0) }
      if streaming {
        Spacer(minLength: 0)
        Label("Turning off input, clipboard or new streams ends the stream in progress.", systemImage: "info.circle")
          .font(.caption)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
          .padding(14)
      }
    }
  }

  private func permissionRow(_ option: DeviceOption, caption: String? = nil) -> some View {
    let mask = option.permission ?? []
    return toggleRow(option, caption: caption, isOn: client.permissions.contains(mask)) {
      await model.setClientPermission(client, mask: mask, enabled: $0)
    }
  }

  // MARK: - Rows

  private var divider: some View { Divider().padding(.leading, 14) }

  private func cardTitle(@ViewBuilder title: () -> some View, @ViewBuilder trailing: () -> some View) -> some View {
    HStack {
      title()
        .font(.subheadline.weight(.semibold))
        .foregroundStyle(.secondary)
      Spacer(minLength: 8)
      trailing()
    }
    .padding(.horizontal, 14)
    .padding(.top, 12)
    .padding(.bottom, 4)
  }

  private func row(_ option: DeviceOption, caption: String? = nil, @ViewBuilder control: () -> some View) -> some View {
    HStack(spacing: 12) {
      VStack(alignment: .leading, spacing: 2) {
        Text(verbatim: option.title)
          .font(.callout)
        if let caption {
          Text(verbatim: caption)
            .font(.caption)
            .foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
        }
      }
      Spacer(minLength: 8)
      control()
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 9)
  }

  private func toggleRow(_ option: DeviceOption, caption: String? = nil, isOn: Bool,
                         set: @escaping (Bool) async -> Void) -> some View {
    row(option, caption: caption) {
      Toggle(isOn: Binding(get: { isOn }, set: { on in Task { await set(on) } })) {
        Text(verbatim: option.title)
      }
      .toggleStyle(.switch)
      .controlSize(.small)
      .labelsHidden()
    }
  }
}

/// Choose the size and refresh rate of the virtual display a device gets.
private struct DisplayModeRows: View {
  let model: AppModel
  let client: PairedClient

  @State private var editingSize = false
  @State private var widthDraft = ""
  @State private var heightDraft = ""

  private struct Size: Hashable {
    let width: Int
    let height: Int
    var text: String { "\(width) × \(height)" }
  }

  private enum Choice: Hashable {
    case device
    case size(Size)
    case custom
  }

  /// iPad screens, largest first.
  private static let iPadSizes = [
    Size(width: 2752, height: 2064), Size(width: 2732, height: 2048),
    Size(width: 2420, height: 1668), Size(width: 2360, height: 1640),
  ]
  private static let wideSizes = [
    Size(width: 3840, height: 2160), Size(width: 2560, height: 1440), Size(width: 1920, height: 1080),
  ]
  private static let refreshRates: [Double] = [60, 90, 120]

  private var mode: ClientDisplayMode? { client.displayModeOverride }
  private var size: Size? { mode.map { Size(width: $0.width, height: $0.height) } }

  private var draftSize: Size? {
    guard let width = Int(widthDraft.trimmingCharacters(in: .whitespaces)),
          let height = Int(heightDraft.trimmingCharacters(in: .whitespaces)),
          ClientDisplayMode.isValidSize(width: width, height: height)
    else {
      return nil
    }
    return Size(width: width, height: height)
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 7) {
      HStack {
        Text("Display Resolution")
          .font(.callout)
        Spacer()
        Picker("Display Resolution", selection: Binding(
          get: { editingSize ? .custom : size.map { .size($0) } ?? .device },
          set: { choose($0) }
        )) {
          Text("Match Device").tag(Choice.device)
          Divider()
          if let size, !(Self.iPadSizes + Self.wideSizes).contains(size) {
            Text(verbatim: size.text).tag(Choice.size(size))
            Divider()
          }
          ForEach(Self.iPadSizes, id: \.self) { Text(verbatim: $0.text).tag(Choice.size($0)) }
          Divider()
          ForEach(Self.wideSizes, id: \.self) { Text(verbatim: $0.text).tag(Choice.size($0)) }
          Divider()
          Text("Custom…").tag(Choice.custom)
        }
        .labelsHidden()
        .fixedSize()
      }

      if editingSize {
        HStack(spacing: 6) {
          Spacer()
          TextField(String(localized: "Width"), text: $widthDraft, prompt: Text(verbatim: "2560"))
            .frame(width: 64)
          Text(verbatim: "×").foregroundStyle(.secondary)
          TextField(String(localized: "Height"), text: $heightDraft, prompt: Text(verbatim: "1440"))
            .frame(width: 64)
          Button("Cancel") { editingSize = false }
          Button("Apply") { applyDraft() }
            .buttonStyle(.borderedProminent)
            .disabled(draftSize == nil)
        }
        .textFieldStyle(.roundedBorder)
        .multilineTextAlignment(.trailing)
        .controlSize(.small)
        .onSubmit { applyDraft() }
        if draftSize == nil, !widthDraft.isEmpty, !heightDraft.isEmpty {
          Text("Use even numbers, from 640 × 480 to 7680 × 4320.")
            .font(.caption)
            .foregroundStyle(.orange)
        }
      }

      if let mode, !editingSize {
        HStack {
          Text("Refresh Rate")
            .font(.callout)
          Spacer()
          Picker("Refresh Rate", selection: Binding(
            get: { mode.refreshRate },
            set: { rate in
              var changed = mode
              changed.refreshRate = rate
              save(changed)
            }
          )) {
            ForEach(Self.refreshRates, id: \.self) { rate in
              Text(verbatim: "\(Int(rate)) Hz").tag(rate)
            }
            if !Self.refreshRates.contains(mode.refreshRate) {
              Text(verbatim: "\(mode.refreshText) Hz").tag(mode.refreshRate)
            }
          }
          .labelsHidden()
          .fixedSize()
        }
      }

      Text(mode == nil
        ? String(localized: "The virtual display takes the resolution and refresh rate VoidLink asks for.")
        : String(localized: "Sets the virtual display from the next stream on. The video keeps the resolution and frame rate chosen in VoidLink."))
        .font(.caption)
        .foregroundStyle(.secondary)
        .fixedSize(horizontal: false, vertical: true)
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 9)
  }

  private func choose(_ choice: Choice) {
    switch choice {
    case .device:
      editingSize = false
      save(nil)
    case .size(let size):
      editingSize = false
      save(ClientDisplayMode(width: size.width, height: size.height, refreshRate: mode?.refreshRate ?? defaultRefreshRate))
    case .custom:
      widthDraft = size.map { String($0.width) } ?? ""
      heightDraft = size.map { String($0.height) } ?? ""
      editingSize = true
    }
  }

  private func applyDraft() {
    guard let draftSize else { return }
    choose(.size(draftSize))
  }

  /// The rate this device last streamed at, if it is one of the choices.
  private var defaultRefreshRate: Double {
    let last = Double(model.recentSessions(for: client).first?.targetFps ?? 0)
    return Self.refreshRates.contains(last) ? last : 60
  }

  private func save(_ mode: ClientDisplayMode?) {
    Task { await model.setClientDisplayMode(client, mode: mode) }
  }
}
