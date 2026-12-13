import HostKit
import SwiftUI

/// The paired devices: which there are, what the selected one is doing, and its options or those
/// all devices share.
public struct DevicesView: View {
  let model: AppModel
  @State private var showingGuide = false
  @State private var confirmingUnpairAll = false

  public init(model: AppModel) {
    self.model = model
  }

  private var selected: PairedClient? {
    model.clients.first { $0.id == model.selectedDeviceID } ?? model.clients.first
  }

  public var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 18) {
        heading

        if let selected {
          if model.clients.count > 1 {
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 10), count: min(model.clients.count, 3)),
                      spacing: 10) {
              ForEach(model.clients) { client in
                DeviceTile(client: client, selected: client.id == selected.id) {
                  model.selectedDeviceID = client.id
                }
              }
            }
          }
          DeviceCard(model: model, client: selected)
            .id(selected.id)
          DeviceOptionsSection(model: model, client: selected)
        } else {
          ContentUnavailableView {
            Label("No Paired Devices", systemImage: "ipad.landscape")
          } description: {
            Text("Pair an iPad or Moonlight client to stream your Mac.")
          } actions: {
            pairButton.buttonStyle(.borderedProminent)
          }
          .frame(maxWidth: .infinity, minHeight: 380)
        }
      }
      .padding(24)
      .frame(maxWidth: 1080)
      .frame(maxWidth: .infinity)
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

  private var heading: some View {
    PageHeading(title: "Devices") {
      Button {
        showingGuide.toggle()
      } label: {
        Image(systemName: "questionmark.circle")
          .foregroundStyle(.secondary)
      }
      .buttonStyle(.borderless)
      .help("Connection Guide")
      .accessibilityLabel(Text("Connection Guide"))
      .popover(isPresented: $showingGuide, arrowEdge: .bottom) {
        ConnectionGuidePopover(model: model)
      }

      if !model.clients.isEmpty {
        Menu {
          Button("Unpair All Devices", systemImage: "trash", role: .destructive) { confirmingUnpairAll = true }
        } label: {
          Image(systemName: "ellipsis.circle")
            .foregroundStyle(.secondary)
        }
        .menuStyle(.borderlessButton)
        .menuIndicator(.hidden)
        .fixedSize()
        .help("More Actions")
        .accessibilityLabel(Text("More Actions"))
        .disabled(model.phase != .running)

        pairButton
      }
    }
  }

  private var pairButton: some View {
    Button {
      model.pairingSheetPresented = true
    } label: {
      Label("Pair Device…", systemImage: "plus")
    }
    .disabled(model.phase != .running)
  }
}

/// A paired device to select, with the one thing about it that matters most.
private struct DeviceTile: View {
  let client: PairedClient
  let selected: Bool
  let action: () -> Void

  private var status: (text: String, color: Color) {
    if client.connected { return (String(localized: "Connected"), .green) }
    if !client.enabled { return (String(localized: "Access paused"), .orange) }
    if client.permissions.isViewOnly { return (String(localized: "View-only"), .orange) }
    return (client.lastSeen.map { Formatting.when($0) } ?? String(localized: "Paired"), .secondary)
  }

  var body: some View {
    Button(action: action) {
      HStack(spacing: 10) {
        Image(systemName: Formatting.deviceSymbol(for: client.name))
          .font(.system(size: 14, weight: .medium))
          .foregroundStyle(client.connected || selected ? Color.accentColor : .secondary)
          .frame(width: 32, height: 32)
          .background((client.connected || selected ? Color.accentColor : .secondary).opacity(0.13), in: .rect(cornerRadius: 8))
          .accessibilityHidden(true)
        VStack(alignment: .leading, spacing: 1) {
          Text(verbatim: client.displayName)
            .font(.callout.weight(.medium))
            .help(client.displayName)
          Text(verbatim: status.text)
            .font(.caption)
            .foregroundStyle(status.color)
        }
        .lineLimit(1)
        Spacer(minLength: 4)
        if client.connected {
          StatusDot(tone: .running, size: 7)
        }
      }
      .padding(.horizontal, 12)
      .padding(.vertical, 10)
    }
    .buttonStyle(HoverHighlightButtonStyle(cornerRadius: 12))
    .background(selected ? Color.accentColor.opacity(0.10) : Color(nsColor: .controlBackgroundColor), in: .rect(cornerRadius: 12))
    .overlay(
      RoundedRectangle(cornerRadius: 12)
        .strokeBorder(selected ? Color.accentColor : Color(nsColor: .separatorColor).opacity(0.6), lineWidth: selected ? 1.5 : 0.5)
    )
    .accessibilityAddTraits(selected ? .isSelected : [])
  }
}

/// What belongs to one device alone: its name, whether it may connect, its commands and its streams.
private struct DeviceCard: View {
  let model: AppModel
  let client: PairedClient

  @State private var renaming = false
  @State private var nameDraft = ""
  @State private var disconnecting = false
  @State private var confirmingUnpair = false
  @State private var inspectedSession: SessionSummary?
  @State private var editingCommands = false

  private var latest: SessionSummary? { model.recentSessions(for: client).first }

  private var streamText: String? {
    let active = model.streams.first { AppModel.clientUUID(for: $0, among: model.clients) == client.uuid }
    let width = active?.width ?? latest?.width ?? 0
    let height = active?.height ?? latest?.height ?? 0
    let fps = active?.targetFps ?? latest?.targetFps ?? 0
    let parts = [
      Formatting.connectionPath(active?.connectionPath ?? latest?.connectionPath ?? ""),
      width > 0 && height > 0 ? "\(width) × \(height)" : nil,
      fps > 0 ? "\(fps) Hz" : nil,
    ].compactMap { $0 }
    return parts.isEmpty ? nil : parts.joined(separator: " · ")
  }

  var body: some View {
    SurfaceCard(padding: 0) {
      header.padding(16)
      Divider()
      HStack(alignment: .top, spacing: 0) {
        cell {
          Toggle("Allow Connections", isOn: Binding(
            get: { client.enabled },
            set: { enabled in Task { await model.setClientEnabled(client, enabled: enabled) } }
          ))
          .toggleStyle(.switch)
          .controlSize(.small)
          .labelsHidden()
        } title: {
          Text("Allow Connections")
        } caption: {
          Text("Turn off to pause this device without unpairing.")
        }
        Divider()
        cell {
          Button("Edit…") { editingCommands = true }
            .controlSize(.small)
            .disabled(model.phase != .running)
        } title: {
          let count = client.doCmds.count + client.undoCmds.count
          HStack(spacing: 6) {
            Text("Commands")
            if count > 0 {
              Text(verbatim: "\(count)").foregroundStyle(.secondary).monospacedDigit()
            }
          }
        } caption: {
          Text("Run commands or shortcuts when this device starts or stops streaming.")
        }
        Divider()
        cell {
          Button("View All") { model.openHistory(device: client) }
            .buttonStyle(.link)
            .font(.callout)
        } title: {
          Text("Last Stream")
        } caption: {
          if let latest {
            Button {
              inspectedSession = latest
            } label: {
              HStack(spacing: 5) {
                Text(verbatim: "\(Formatting.when(latest.startTime)) · \(Formatting.duration(latest.durationSeconds))")
                if latest.verdict == "degraded" || latest.verdict == "failed" {
                  VerdictLabel(verdict: latest.verdict)
                    .foregroundStyle(VerdictLabel.color(latest.verdict))
                }
                Image(systemName: "chevron.right").foregroundStyle(.tertiary)
              }
            }
            .buttonStyle(.plain)
          } else {
            Text("No recent streams from this device")
          }
        }
      }
      .fixedSize(horizontal: false, vertical: true)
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

  private func cell(@ViewBuilder control: () -> some View, @ViewBuilder title: () -> some View,
                    @ViewBuilder caption: () -> some View) -> some View {
    VStack(alignment: .leading, spacing: 4) {
      HStack(spacing: 8) {
        title().font(.callout.weight(.medium))
        Spacer(minLength: 4)
        control()
      }
      .frame(minHeight: 22)
      caption()
        .font(.caption)
        .foregroundStyle(.secondary)
        .fixedSize(horizontal: false, vertical: true)
    }
    .padding(14)
    .frame(maxWidth: .infinity, alignment: .topLeading)
  }

  private var header: some View {
    HStack(spacing: 12) {
      Image(systemName: Formatting.deviceSymbol(for: client.name))
        .font(.system(size: 20, weight: .medium))
        .foregroundStyle(client.connected ? Color.white : .secondary)
        .frame(width: 46, height: 46)
        .background(client.connected ? AnyShapeStyle(Color.accentColor) : AnyShapeStyle(.quaternary), in: .rect(cornerRadius: 11))
        .accessibilityHidden(true)

      VStack(alignment: .leading, spacing: 3) {
        if renaming {
          HStack(spacing: 6) {
            TextField(String(localized: "Device Name"), text: $nameDraft)
              .textFieldStyle(.roundedBorder)
              .frame(maxWidth: 220)
              .onSubmit { commitRename() }
            Button("Save") { commitRename() }
              .buttonStyle(.borderedProminent)
              .disabled(nameDraft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
            Button("Cancel") { renaming = false }
          }
          .controlSize(.small)
        } else {
          Text(verbatim: client.displayName)
            .font(.title3.weight(.semibold))
            .lineLimit(1)
            .help(client.displayName)
        }
        HStack(spacing: 6) {
          status
          if let streamText {
            Text(verbatim: "·")
            Text(verbatim: streamText)
          }
        }
        .font(.caption)
        .foregroundStyle(.secondary)
        .lineLimit(1)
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
      Menu {
        Button("Rename", systemImage: "pencil") {
          nameDraft = client.name
          renaming = true
        }
        Divider()
        Button("Unpair…", systemImage: "trash", role: .destructive) { confirmingUnpair = true }
      } label: {
        Image(systemName: "ellipsis.circle")
          .foregroundStyle(.secondary)
      }
      .menuStyle(.borderlessButton)
      .menuIndicator(.hidden)
      .fixedSize()
      .help("More Actions")
      .accessibilityLabel(Text("More Actions"))
      .disabled(model.phase != .running)
    }
  }

  @ViewBuilder private var status: some View {
    if client.connected {
      StatusDot(tone: .running, size: 7)
      Text("Connected now").foregroundStyle(.green)
    } else if !client.enabled {
      Text("Access paused").foregroundStyle(.orange)
    } else if let seen = client.lastSeen {
      Text("Last seen \(Formatting.when(seen))")
    } else if let paired = client.pairedAt {
      Text("Paired \(Formatting.when(paired))")
    } else {
      Text("Paired")
    }
  }

  private func commitRename() {
    let target = nameDraft.trimmingCharacters(in: .whitespacesAndNewlines)
    renaming = false
    guard !target.isEmpty, target != client.name else { return }
    Task { await model.renameClient(client, to: target) }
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
