import HostKit
import SwiftUI

/// Devices management: full-height macOS split view with paired device list on the left and
/// single-column per-device display, permissions, history, and unpair controls on the right.
public struct DevicesView: View {
  let model: AppModel
  @State private var showingGuide = false
  @State private var confirmingUnpairAll = false

  public init(model: AppModel) {
    self.model = model
  }

  private var selectedClient: PairedClient? {
    if let id = model.selectedDeviceID, let match = model.clients.first(where: { $0.id == id }) {
      return match
    }
    return model.clients.first
  }

  public var body: some View {
    HStack(spacing: 0) {
      sidebar
        .frame(width: 248)
        .background(Color(nsColor: .underPageBackgroundColor).opacity(0.65))

      Divider()

      detailArea
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
    .alert("Unpair all devices?", isPresented: $confirmingUnpairAll) {
      Button("Cancel", role: .cancel) {}
      Button("Unpair All", role: .destructive) {
        Task { await model.unpairAllClients() }
      }
    } message: {
      Text("Every paired device will be disconnected and must pair again with a new PIN.")
    }
  }

  private var sidebar: some View {
    VStack(spacing: 0) {
      HStack {
        Text("Paired Devices")
          .font(.subheadline.weight(.semibold))
          .foregroundStyle(.secondary)
        Spacer()
        if !model.clients.isEmpty {
          Text(verbatim: "\(model.clients.count)")
            .font(.caption.weight(.medium))
            .foregroundStyle(.tertiary)
            .monospacedDigit()
        }
      }
      .padding(.horizontal, 14)
      .padding(.vertical, 11)

      Divider()

      if model.clients.isEmpty {
        VStack(spacing: 6) {
          Spacer()
          Text("No paired devices yet")
            .font(.callout)
            .foregroundStyle(.secondary)
          Spacer()
        }
        .padding(16)
      } else {
        ScrollView {
          VStack(spacing: 3) {
            ForEach(model.clients) { client in
              DeviceSidebarRow(
                client: client,
                isSelected: selectedClient?.id == client.id
              ) {
                model.selectedDeviceID = client.id
              }
            }
          }
          .padding(8)
        }
      }

      Divider()

      HStack(spacing: 8) {
        Button {
          model.pairingSheetPresented = true
        } label: {
          Label("Pair Device…", systemImage: "plus")
        }
        .disabled(model.phase != .running)

        Spacer()

        if !model.clients.isEmpty {
          Menu {
            Button(role: .destructive) {
              confirmingUnpairAll = true
            } label: {
              Label("Unpair All Devices", systemImage: "trash")
            }
          } label: {
            Image(systemName: "ellipsis.circle")
              .opacity(0.6)
          }
          .menuStyle(.borderlessButton)
          .menuIndicator(.hidden)
          .fixedSize()
          .help("More Actions")
          .accessibilityLabel(Text("More Actions"))
          .disabled(model.phase != .running)
        }

        Button {
          showingGuide.toggle()
        } label: {
          Image(systemName: "questionmark.circle")
            .foregroundStyle(.secondary)
        }
        .buttonStyle(.borderless)
        .help("Connection Guide")
        .popover(isPresented: $showingGuide, arrowEdge: .top) {
          ConnectionGuidePopover(model: model)
        }
      }
      .padding(.horizontal, 12)
      .padding(.vertical, 9)
    }
  }

  @ViewBuilder private var detailArea: some View {
    if let client = selectedClient {
      DeviceDetailPane(model: model, client: client)
        .id(client.id)
    } else {
      ContentUnavailableView {
        Label("No Paired Devices", systemImage: "ipad.landscape")
      } description: {
        Text("Pair an iPad or Moonlight client to stream your Mac.")
      } actions: {
        Button("Pair Device…") {
          model.pairingSheetPresented = true
        }
        .buttonStyle(.borderedProminent)
        .disabled(model.phase != .running)
      }
    }
  }
}

private struct DeviceSidebarRow: View {
  let client: PairedClient
  let isSelected: Bool
  let action: () -> Void

  private var subtitle: String {
    if client.connected {
      return String(localized: "Connected")
    }
    if !client.enabled {
      return String(localized: "Access paused")
    }
    if client.permissions.isViewOnly {
      return String(localized: "View-only")
    }
    if let seen = client.lastSeen {
      return Formatting.when(seen)
    }
    return String(localized: "Paired")
  }

  var body: some View {
    Button(action: action) {
      HStack(spacing: 10) {
        Image(systemName: Formatting.deviceSymbol(for: client.name))
          .font(.system(size: 13, weight: .medium))
          .foregroundStyle(isSelected ? Color.white : (client.connected ? Color.accentColor : Color.secondary))
          .frame(width: 28, height: 28)
          .background(
            isSelected
              ? Color.white.opacity(0.22)
              : (client.connected ? Color.accentColor.opacity(0.14) : Color.secondary.opacity(0.12)),
            in: .rect(cornerRadius: 7)
          )

        VStack(alignment: .leading, spacing: 1) {
          Text(verbatim: client.name.isEmpty ? client.uuid : client.name)
            .font(.callout.weight(.medium))
            .foregroundStyle(isSelected ? Color.white : Color.primary)
            .lineLimit(1)
          Text(verbatim: subtitle)
            .font(.caption)
            .foregroundStyle(isSelected ? AnyShapeStyle(Color.white.opacity(0.82)) : AnyShapeStyle(client.permissions.isViewOnly && !client.connected ? Color.orange : Color.secondary))
            .lineLimit(1)
        }

        Spacer(minLength: 4)

        if client.connected {
          Circle()
            .fill(isSelected ? Color.white : Color.green)
            .frame(width: 7, height: 7)
            .accessibilityHidden(true)
        }
      }
      .padding(.horizontal, 9)
      .padding(.vertical, 7)
      .frame(maxWidth: .infinity, alignment: .leading)
      .background(isSelected ? Color.accentColor : Color.clear, in: .rect(cornerRadius: 8))
      .contentShape(.rect(cornerRadius: 8))
    }
    .buttonStyle(.plain)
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
    .padding(.vertical, 10)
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

private struct DeviceDetailPane: View {
  let model: AppModel
  let client: PairedClient

  @State private var renaming = false
  @State private var nameDraft = ""
  @State private var disconnecting = false
  @State private var confirmingUnpair = false
  @State private var confirmingFullAccess = false
  @State private var inspectedSession: SessionSummary?
  @State private var editingCommands = false

  private static let scalePresets = [100, 125, 150, 175, 200, 250, 300]

  private var defaultScaleLabel: String {
    let scale = model.config?.virtualDisplayScale ?? -1
    return scale < 0 ? String(localized: "Auto") : "\(max(scale, 100))%"
  }

  private var clientRecent: [SessionSummary] {
    model.recentSessions(for: client)
  }

  private var latestStreamMetaText: String? {
    let active = model.streams.first { AppModel.clientUUID(for: $0, among: model.clients) == client.uuid }
    let recent = clientRecent.first
    var parts: [String] = []
    if let path = Formatting.connectionPath(active?.connectionPath ?? recent?.connectionPath ?? "") {
      parts.append(path)
    }
    let width = active?.width ?? recent?.width ?? 0
    let height = active?.height ?? recent?.height ?? 0
    let fps = active?.targetFps ?? recent?.targetFps ?? 0
    if width > 0, height > 0 {
      parts.append("\(width) × \(height)")
    }
    if fps > 0 {
      parts.append("\(fps) Hz")
    }
    return parts.isEmpty ? nil : parts.joined(separator: " · ")
  }

  private var layoutFootnote: String {
    switch client.virtualDisplayLayout {
    case "extended":
      String(localized: "Always uses Extend for this device, overriding VoidLink's Desktop entry.")
    case "exclusive":
      String(localized: "Always uses Replace Main for this device, overriding VoidLink's Desktop entry.")
    default:
      String(localized: "Follows the Desktop entry chosen in VoidLink.")
    }
  }

  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 18) {
        header

        if !client.enabled {
          pausedAccessBanner
        }

        if client.permissions.isViewOnly {
          viewOnlyBanner
        }

        displaySection
        inputSection
        permissionsSection
        commandsSection
        recentSection
        dangerZone
      }
      .frame(maxWidth: 624, alignment: .leading)
      .padding(.horizontal, 28)
      .padding(.vertical, 22)
      .frame(maxWidth: .infinity, alignment: .center)
    }
    .sheet(item: $inspectedSession) { session in
      SessionDetailSheet(model: model, session: session)
    }
    .sheet(isPresented: $editingCommands) {
      DeviceCommandsSheet(model: model, client: client)
    }
    .task(id: client.uuid) {
      await model.loadRecentSessions(for: client.uuid)
    }
    .alert("Unpair \(client.name)?", isPresented: $confirmingUnpair) {
      Button("Cancel", role: .cancel) {}
      Button("Unpair", role: .destructive) {
        Task { await model.unpair(client) }
      }
    } message: {
      if client.connected {
        Text("This disconnects the device now and requires pairing with a new PIN to connect again.")
      } else {
        Text("The device will need to pair with a new PIN to connect again.")
      }
    }
  }

  private var header: some View {
    HStack(alignment: .center, spacing: 12) {
      Image(systemName: Formatting.deviceSymbol(for: client.name))
        .font(.system(size: 18, weight: .medium))
        .foregroundStyle(client.connected ? Color.white : Color.secondary)
        .frame(width: 40, height: 40)
        .background(client.connected ? AnyShapeStyle(Color.accentColor) : AnyShapeStyle(.quaternary), in: .rect(cornerRadius: 10))
        .accessibilityHidden(true)

      VStack(alignment: .leading, spacing: 2) {
        if renaming {
          HStack(spacing: 6) {
            TextField(String(localized: "Device Name"), text: $nameDraft)
              .textFieldStyle(.roundedBorder)
              .frame(maxWidth: 220)
              .onSubmit { commitRename() }
            Button("Save") { commitRename() }
              .buttonStyle(.borderedProminent)
              .controlSize(.small)
              .disabled(nameDraft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
            Button("Cancel") { renaming = false }
              .controlSize(.small)
          }
        } else {
          HStack(spacing: 6) {
            Text(verbatim: client.name.isEmpty ? client.uuid : client.name)
              .font(.title2.weight(.semibold))
              .lineLimit(1)
              .help(client.name)
            Button {
              nameDraft = client.name
              renaming = true
            } label: {
              Image(systemName: "pencil")
                .font(.caption)
                .foregroundStyle(.secondary)
            }
            .buttonStyle(.borderless)
            .help("Rename")
          }
        }

        HStack(spacing: 6) {
          if client.connected {
            StatusDot(tone: .running, size: 7)
            Text("Connected now")
              .foregroundStyle(.green)
          } else if let seen = client.lastSeen {
            Text("Last seen \(Formatting.when(seen))")
              .foregroundStyle(.secondary)
          } else if let paired = client.pairedAt {
            Text("Paired \(Formatting.when(paired))")
              .foregroundStyle(.secondary)
          } else {
            Text("Paired")
              .foregroundStyle(.secondary)
          }
          if (client.connected || client.lastSeen != nil), let paired = client.pairedAt {
            Text(verbatim: "·")
              .foregroundStyle(.tertiary)
            Text("Paired \(Formatting.when(paired))")
              .foregroundStyle(.secondary)
          }
        }
        .font(.caption)

        if let meta = latestStreamMetaText {
          Text(verbatim: meta)
            .font(.caption)
            .foregroundStyle(.tertiary)
            .lineLimit(1)
        }
      }

      Spacer(minLength: 8)

      if client.connected {
        Button("Disconnect") {
          disconnecting = true
          Task {
            await model.disconnect(client: client)
            disconnecting = false
          }
        }
        .disabled(disconnecting)
      }
    }
  }

  private func commitRename() {
    let target = nameDraft.trimmingCharacters(in: .whitespacesAndNewlines)
    renaming = false
    guard !target.isEmpty, target != client.name else { return }
    Task { await model.renameClient(client, to: target) }
  }

  private var pausedAccessBanner: some View {
    HStack(spacing: 12) {
      Image(systemName: "pause.circle.fill")
        .foregroundStyle(.orange)
      VStack(alignment: .leading, spacing: 2) {
        Text("Access paused")
          .font(.callout.weight(.semibold))
        Text("This device stays paired, but cannot connect until you resume access.")
          .font(.caption)
          .foregroundStyle(.secondary)
      }
      Spacer(minLength: 8)
      Button("Resume Access") {
        Task { await model.setClientEnabled(client, enabled: true) }
      }
    }
    .padding(12)
    .background(Color.orange.opacity(0.11), in: .rect(cornerRadius: 10))
    .overlay(
      RoundedRectangle(cornerRadius: 10)
        .strokeBorder(Color.orange.opacity(0.28), lineWidth: 0.75)
    )
  }

  private var viewOnlyBanner: some View {
    HStack(spacing: 12) {
      Image(systemName: "eye.fill")
        .foregroundStyle(.orange)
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
    .padding(12)
    .background(Color.orange.opacity(0.11), in: .rect(cornerRadius: 10))
    .overlay(
      RoundedRectangle(cornerRadius: 10)
        .strokeBorder(Color.orange.opacity(0.28), lineWidth: 0.75)
    )
  }

  private var displaySection: some View {
    // Sentinel -2 represents "Use Default (nil)".
    let scaleSelection = Binding<Int>(
      get: { client.virtualDisplayScaleOverride ?? -2 },
      set: { val in
        let override: Int? = (val == -2) ? nil : val
        Task { await model.setClientScale(client, percent: override) }
      }
    )
    let layoutSelection = Binding<String>(
      get: {
        switch client.virtualDisplayLayout {
        case "extended", "exclusive": client.virtualDisplayLayout
        default: ""
        }
      },
      set: { layout in
        Task { await model.setClientLayout(client, layout: layout) }
      }
    )

    return VStack(alignment: .leading, spacing: 8) {
      HStack {
        Text("Display").font(.headline)
        Spacer()
        Button("Desktop Arrangement") { model.selectedPage = .displays }.buttonStyle(.link)
      }

      SurfaceCard(padding: 0) {
        HStack {
          Text("UI Scale")
            .font(.callout)
          Spacer()
          Picker("UI Scale", selection: scaleSelection) {
            Text("Use Default (\(defaultScaleLabel))").tag(-2)
            Divider()
            Text("Auto").tag(-1)
            ForEach(Self.scalePresets, id: \.self) { pct in
              Text(verbatim: "\(pct)%").tag(pct)
            }
            if let custom = client.virtualDisplayScaleOverride,
               custom >= 0, !Self.scalePresets.contains(custom) {
              Text(verbatim: "\(custom)%").tag(custom)
            }
          }
          .labelsHidden()
          .fixedSize()
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)

        Divider().padding(.leading, 14)

        DisplayModeRows(model: model, client: client)
          .id(client.uuid)

        Divider().padding(.leading, 14)

        VStack(alignment: .leading, spacing: 7) {
          HStack {
            Text("Layout Lock")
              .font(.callout)
            Spacer()
            Picker("Layout Lock", selection: layoutSelection) {
              Text("Unset").tag("")
              Text("Extend").tag("extended")
              Text("Replace Main").tag("exclusive")
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .frame(maxWidth: 250)
          }
          Text(verbatim: layoutFootnote)
            .font(.caption)
            .foregroundStyle(.secondary)
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)

        Divider().padding(.leading, 14)

        HStack(spacing: 12) {
          VStack(alignment: .leading, spacing: 2) {
            Text("10-bit SDR for HDR")
              .font(.callout)
            Text("Serves HDR requests as 10-bit SDR to avoid washed-out colors on SDR screens.")
              .font(.caption)
              .foregroundStyle(.secondary)
          }
          Spacer()
          Toggle("10-bit SDR for HDR", isOn: Binding(
            get: { client.prefer10BitSdr },
            set: { val in Task { await model.setClientPrefer10BitSdr(client, enabled: val) } }
          ))
          .toggleStyle(.switch)
          .labelsHidden()
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 9)
      }
    }
  }

  /// The input a device can send. Game controllers aren't among it: the service can't make virtual
  /// ones on macOS (`alloc_gamepad` in src/platform/macos/input.cpp).
  private static let inputMask: ClientPermissions = [.touchAndPen, .keyboardAndMouse]

  private var inputSection: some View {
    let inputs = client.permissions.intersection(Self.inputMask)
    return VStack(alignment: .leading, spacing: 8) {
      HStack {
        Text("Input Devices").font(.headline)
        Spacer()
        Menu {
          Button("Enable All Input") {
            Task { await model.setClientPermission(client, mask: Self.inputMask, enabled: true) }
          }
          Button("Disable All Input") {
            Task { await model.setClientPermission(client, mask: Self.inputMask, enabled: false) }
          }
        } label: {
          Text(verbatim: inputs == Self.inputMask ? String(localized: "All Input")
            : inputs.isEmpty ? String(localized: "No Input") : String(localized: "Custom"))
        }
        .fixedSize()
      }
      SurfaceCard(padding: 0) {
        permissionToggle(title: "Touch & Apple Pencil", mask: .touchAndPen)
        Divider().padding(.leading, 14)
        permissionToggle(title: "Keyboard & Mouse", mask: .keyboardAndMouse)
      }
    }
  }

  private var permissionsSection: some View {
    VStack(alignment: .leading, spacing: 8) {
      Text("Access & Sharing").font(.headline)
        .padding(.horizontal, 2)

      SurfaceCard(padding: 0) {
        switchRow(
          title: "Allow Connections",
          subtitle: String(localized: "Turn off to pause this device without unpairing."),
          isOn: Binding(
            get: { client.enabled },
            set: { enabled in Task { await model.setClientEnabled(client, enabled: enabled) } }
          )
        )
        Divider().padding(.leading, 14)
        permissionToggle(title: "Clipboard Sync", mask: .clipboard)
        Divider().padding(.leading, 14)
        permissionToggle(
          title: "Start New Streams",
          subtitle: String(localized: "Allows launching a new stream when no session is running."),
          mask: .launch
        )
        Divider().padding(.leading, 14)
        switchRow(title: "Allow Putting Mac to Sleep", isOn: Binding(
          get: { client.allowSleep },
          set: { allowed in Task { await model.setClientAllowSleep(client, allowed: allowed) } }
        ))
      }
    }
  }

  private func switchRow(title: LocalizedStringKey, subtitle: String? = nil,
                         isOn: Binding<Bool>) -> some View {
    HStack(spacing: 12) {
      VStack(alignment: .leading, spacing: 2) {
        Text(title)
          .font(.callout)
        if let subtitle {
          Text(verbatim: subtitle)
            .font(.caption)
            .foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
        }
      }
      Spacer()
      Toggle(title, isOn: isOn)
        .toggleStyle(.switch)
        .labelsHidden()
    }
    .padding(.horizontal, 14)
    .padding(.vertical, subtitle == nil ? 8 : 9)
  }

  private func permissionToggle(title: LocalizedStringKey, subtitle: String? = nil,
                                mask: ClientPermissions) -> some View {
    switchRow(title: title, subtitle: subtitle, isOn: Binding(
      get: { client.permissions.contains(mask) },
      set: { enabled in
        Task { await model.setClientPermission(client, mask: mask, enabled: enabled) }
      }
    ))
  }

  private var commandsSection: some View {
    let count = client.doCmds.count + client.undoCmds.count
    return VStack(alignment: .leading, spacing: 8) {
      Text("Automation").font(.headline)
        .padding(.horizontal, 2)

      SurfaceCard(padding: 0) {
        HStack(spacing: 12) {
          VStack(alignment: .leading, spacing: 2) {
            Text("Commands")
              .font(.callout)
            Text("Run commands or shortcuts when this device starts or stops streaming.")
              .font(.caption)
              .foregroundStyle(.secondary)
          }
          Spacer()
          if count > 0 {
            Text(verbatim: "\(count)").foregroundStyle(.secondary).font(.callout)
          }
          Button("Edit…") { editingCommands = true }
            .controlSize(.small)
            .disabled(model.phase != .running)
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
      }
    }
  }

  private var recentSection: some View {
    VStack(alignment: .leading, spacing: 8) {
      HStack {
        Text("Recent Connections")
          .font(.subheadline.weight(.semibold))
          .foregroundStyle(.secondary)
        Spacer()
        Button("View All") {
          model.openHistory(device: client)
        }
        .buttonStyle(.link)
        .font(.callout)
      }
      .padding(.horizontal, 2)

      SurfaceCard(padding: 0) {
        if clientRecent.isEmpty {
          Text("No recent streams from this device")
            .font(.callout)
            .foregroundStyle(.secondary)
            .padding(14)
        } else {
          ForEach(Array(clientRecent.prefix(3).enumerated()), id: \.element.id) { index, session in
            if index > 0 {
              Divider().padding(.leading, 14)
            }
            Button {
              inspectedSession = session
            } label: {
              HStack {
                VStack(alignment: .leading, spacing: 2) {
                  HStack(spacing: 6) {
                    Text(verbatim: session.appName.isEmpty ? "Desktop" : session.appName)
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
                Text(verbatim: Formatting.duration(session.durationSeconds))
                  .font(.callout)
                  .foregroundStyle(.secondary)
                  .monospacedDigit()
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

  private var dangerZone: some View {
    VStack(alignment: .leading, spacing: 8) {
      Text("Danger Zone")
        .font(.subheadline.weight(.semibold))
        .foregroundStyle(.secondary)
        .padding(.horizontal, 2)

      SurfaceCard(padding: 0) {
        HStack(spacing: 12) {
          VStack(alignment: .leading, spacing: 2) {
            Text("Unpair Device")
              .font(.callout)
            Text("Remove this device so it must pair again before reconnecting.")
              .font(.caption)
              .foregroundStyle(.secondary)
          }
          Spacer(minLength: 8)
          Button(role: .destructive) {
            confirmingUnpair = true
          } label: {
            Text("Unpair…")
              .foregroundStyle(.red)
          }
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
      }
    }
  }
}

private struct ConnectionGuidePopover: View {
  let model: AppModel

  var body: some View {
    VStack(alignment: .leading, spacing: 10) {
      Text("How to Connect")
        .font(.headline)
      Text("1. Open VoidLink on your iPad and wait for this Mac to appear, or enter the LAN address manually.")
        .font(.callout)
      Text("2. Select this Mac to display a 4-digit pairing PIN on your device.")
        .font(.callout)
      Text("3. Click Pair Device… here and enter that PIN.")
        .font(.callout)
      if let lan = model.addresses.lanIPv4 {
        Divider()
        HStack {
          Text("LAN Address")
            .font(.caption)
            .foregroundStyle(.secondary)
          Spacer()
          CopyableAddressPill(title: "LAN", address: lan)
        }
      }
    }
    .padding(16)
    .frame(width: 300)
  }
}

/// Native macOS modal sheet for pairing a device by 4-digit PIN or 3-minute one-time code (OTP).
public struct PairingSheet: View {
  enum Mode: String, CaseIterable, Identifiable {
    case pin, otp
    var id: String { rawValue }
  }

  let model: AppModel
  @Environment(\.dismiss) private var dismiss
  @State private var mode: Mode = .pin
  @State private var pin = ""
  @State private var deviceName = ""
  @State private var passphrase = ""
  @State private var otpResult: OTPResponse?
  @State private var otpExpiresAt: Date?
  @State private var remainingSeconds = 0
  @State private var copiedOTP = false
  @State private var errorMessage: String?
  @State private var submitting = false

  public init(model: AppModel) {
    self.model = model
  }

  private var countdownText: String {
    let m = remainingSeconds / 60
    let s = remainingSeconds % 60
    return String(format: "%d:%02d", m, s)
  }

  public var body: some View {
    VStack(alignment: .leading, spacing: 15) {
      HStack(spacing: 12) {
        Image(systemName: mode == .pin ? "lock.ipad" : "key.radiowaves.forward")
          .font(.system(size: 26, weight: .light))
          .foregroundStyle(.tint)
          .frame(width: 34)
          .accessibilityHidden(true)
        VStack(alignment: .leading, spacing: 2) {
          Text("Pair a Device")
            .font(.headline)
          Text(verbatim: mode == .pin
               ? String(localized: "Enter the 4-digit PIN shown in VoidLink on your device.")
               : String(localized: "Create a 3-minute code to pair remotely without walking back to this Mac."))
            .font(.callout)
            .foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
        }
      }

      Picker("Pairing Method", selection: $mode) {
        Text("Enter PIN").tag(Mode.pin)
        Text("One-Time Code").tag(Mode.otp)
      }
      .pickerStyle(.segmented)
      .labelsHidden()
      .frame(maxWidth: .infinity)
      .onChange(of: mode) { _, _ in
        errorMessage = nil
      }

      if mode == .pin {
        pinBody
      } else {
        otpBody
      }

      if let errorMessage {
        Text(verbatim: errorMessage)
          .font(.callout)
          .foregroundStyle(.red)
          .fixedSize(horizontal: false, vertical: true)
      }

      HStack {
        Button("Cancel") {
          dismiss()
        }
        .keyboardShortcut(.cancelAction)

        Spacer()

        if submitting {
          ProgressView()
            .controlSize(.small)
            .padding(.trailing, 4)
        }

        if mode == .pin {
          Button("Pair") {
            submitPin()
          }
          .buttonStyle(.borderedProminent)
          .keyboardShortcut(.defaultAction)
          .disabled(pin.count != 4 || submitting)
        } else if otpResult == nil {
          Button("Generate Code") {
            generateOTP()
          }
          .buttonStyle(.borderedProminent)
          .keyboardShortcut(.defaultAction)
          .disabled(passphrase.trimmingCharacters(in: .whitespacesAndNewlines).count < 4 || submitting)
        } else {
          Button("Done") {
            dismiss()
          }
          .buttonStyle(.borderedProminent)
          .keyboardShortcut(.defaultAction)
        }
      }
    }
    .padding(22)
    .frame(width: 400)
    .task(id: otpExpiresAt) {
      guard let expiresAt = otpExpiresAt else { return }
      while !Task.isCancelled {
        let left = max(0, Int(ceil(expiresAt.timeIntervalSinceNow)))
        remainingSeconds = left
        if left == 0 {
          otpResult = nil
          otpExpiresAt = nil
          break
        }
        try? await Task.sleep(for: .seconds(1))
      }
    }
  }

  private var pinBody: some View {
    VStack(alignment: .leading, spacing: 10) {
      VStack(alignment: .leading, spacing: 4) {
        Text("PIN")
          .font(.caption.weight(.medium))
          .foregroundStyle(.secondary)
        TextField(text: $pin, prompt: Text(verbatim: "0000")) { EmptyView() }
          .labelsHidden()
          .textFieldStyle(.roundedBorder)
          .font(.system(size: 22, weight: .semibold, design: .monospaced))
          .multilineTextAlignment(.center)
          .onChange(of: pin) { _, newValue in
            let digits = String(newValue.filter(\.isNumber).prefix(4))
            if digits != newValue {
              pin = digits
            }
            errorMessage = nil
          }
          .onSubmit { submitPin() }
      }

      VStack(alignment: .leading, spacing: 4) {
        Text("Device Name")
          .font(.caption.weight(.medium))
          .foregroundStyle(.secondary)
        TextField(text: $deviceName, prompt: Text(verbatim: "iPad Pro")) { EmptyView() }
          .labelsHidden()
          .textFieldStyle(.roundedBorder)
          .onSubmit { submitPin() }
      }
    }
  }

  @ViewBuilder private var otpBody: some View {
    if let otp = otpResult {
      let hostIP = !otp.ip.isEmpty ? otp.ip : (model.addresses.lanIPv4 ?? "")
      let hostLabel = !otp.name.isEmpty ? otp.name : model.hostName
      VStack(spacing: 10) {
        Text(verbatim: otp.otp)
          .font(.system(size: 32, weight: .bold, design: .monospaced))
          .tracking(6)
          .textSelection(.enabled)
        Text("Expires in \(countdownText)")
          .font(.caption)
          .foregroundStyle(.secondary)
          .monospacedDigit()
        if !hostIP.isEmpty || !hostLabel.isEmpty {
          HStack(spacing: 8) {
            if !hostLabel.isEmpty {
              Text(verbatim: hostLabel)
                .font(.caption.weight(.medium))
                .foregroundStyle(.secondary)
                .lineLimit(1)
            }
            if !hostIP.isEmpty {
              CopyableAddressPill(title: "Host", address: hostIP)
            }
          }
        }
        HStack(spacing: 8) {
          Button {
            copyToPasteboard(otp.otp)
            copiedOTP = true
            Task {
              try? await Task.sleep(for: .seconds(1.5))
              copiedOTP = false
            }
          } label: {
            Label(copiedOTP ? String(localized: "Copied") : String(localized: "Copy Code"),
                  systemImage: copiedOTP ? "checkmark" : "doc.on.doc")
          }
          Button("Generate New") {
            otpResult = nil
            otpExpiresAt = nil
          }
        }
      }
      .padding(16)
      .frame(maxWidth: .infinity)
      .background(.quaternary.opacity(0.45), in: .rect(cornerRadius: 10))
    } else {
      VStack(alignment: .leading, spacing: 10) {
        VStack(alignment: .leading, spacing: 4) {
          Text("Passphrase")
            .font(.caption.weight(.medium))
            .foregroundStyle(.secondary)
          TextField(String(localized: "At least 4 characters"), text: $passphrase)
            .textFieldStyle(.roundedBorder)
            .onChange(of: passphrase) { _, _ in errorMessage = nil }
            .onSubmit { generateOTP() }
        }
        VStack(alignment: .leading, spacing: 4) {
          Text("Device Name")
            .font(.caption.weight(.medium))
            .foregroundStyle(.secondary)
          TextField(text: $deviceName, prompt: Text(verbatim: "iPad Pro")) { EmptyView() }
            .labelsHidden()
            .textFieldStyle(.roundedBorder)
            .onSubmit { generateOTP() }
        }
      }
    }
  }

  private func submitPin() {
    guard pin.count == 4, !submitting else { return }
    submitting = true
    errorMessage = nil
    Task {
      let err = await model.pair(pin: pin, name: deviceName)
      submitting = false
      if let err {
        errorMessage = err
      } else {
        dismiss()
      }
    }
  }

  private func generateOTP() {
    guard !submitting else { return }
    submitting = true
    errorMessage = nil
    Task {
      let (resp, err) = await model.requestOTP(passphrase: passphrase, deviceName: deviceName)
      submitting = false
      if let err {
        errorMessage = err
      } else if let resp {
        otpResult = resp
        otpExpiresAt = Date().addingTimeInterval(180)
        remainingSeconds = 180
      }
    }
  }
}
