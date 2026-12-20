import AppKit
import HostKit
import SwiftUI

/// The Settings window (⌘,), organized into 5 native macOS tabs with adaptive height.
public struct SettingsView: View {
  let model: AppModel
  let loginItem: LoginItem

  public init(model: AppModel, loginItem: LoginItem) {
    self.model = model
    self.loginItem = loginItem
  }

  public var body: some View {
    let tabSelection = Binding<SettingsTab>(
      get: { model.selectedSettingsTab },
      set: { model.selectedSettingsTab = $0 }
    )

    VStack(spacing: 0) {
      if model.restartNeeded {
        RestartNeededSettingsBanner(model: model)
      }
      if model.deferredPending, !model.streams.isEmpty {
        DeferredApplyBanner(model: model)
      }
      TabView(selection: tabSelection) {
        Tab("General", systemImage: "gearshape", value: SettingsTab.general) {
          GeneralSettings(model: model, loginItem: loginItem)
        }
        Tab("Display & Input", systemImage: "display", value: SettingsTab.display) {
          DisplaySettings(model: model)
        }
        Tab("Audio", systemImage: "speaker.wave.2", value: SettingsTab.audio) {
          AudioSettings(model: model)
        }
        Tab("Network", systemImage: "network", value: SettingsTab.network) {
          NetworkSettings(model: model)
        }
        Tab("Permissions", systemImage: "hand.raised", value: SettingsTab.privacy) {
          PrivacyMoreSettings(model: model)
        }
      }
    }
    .frame(width: 560)
    .fixedSize(horizontal: false, vertical: true)
    .modifier(NoticeAlert(model: model))
    .onAppear { model.surfaceAppeared() }
    .onDisappear { model.surfaceDisappeared() }
  }
}

/// Non-blocking inline banner shown across every Settings tab when a change requires restarting
/// the background streaming service.
private struct RestartNeededSettingsBanner: View {
  let model: AppModel

  var body: some View {
    HStack(spacing: 10) {
      Image(systemName: "exclamationmark.triangle.fill")
        .foregroundStyle(.orange)
      Text("Restart the service for network changes to take effect. Streams in progress end.")
        .font(.callout)
      Spacer(minLength: 8)
      if model.canControlService {
        Button("Restart Service") {
          model.requestServiceRestart()
        }
        .buttonStyle(.borderedProminent)
        .controlSize(.small)
      }
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 8)
    .background(Color.orange.opacity(0.12))
    Divider()
  }
}

/// Non-blocking inline banner shown when a config change is queued until the active stream ends.
private struct DeferredApplyBanner: View {
  let model: AppModel

  var body: some View {
    HStack(spacing: 8) {
      Image(systemName: "clock")
        .foregroundStyle(.tint)
      Text("Saved changes will apply after the current stream ends.")
        .font(.callout)
      Spacer()
      Button {
        model.dismissDeferred()
      } label: {
        Image(systemName: "xmark")
          .font(.caption.weight(.semibold))
          .foregroundStyle(.secondary)
      }
      .buttonStyle(.borderless)
      .help("Dismiss")
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 8)
    .background(Color.accentColor.opacity(0.10))
    Divider()
  }
}

/// Tab 1: Host Name, Open at Login, and About.
struct GeneralSettings: View {
  let model: AppModel
  let loginItem: LoginItem
  @AppStorage("showInMenuBar") private var showInMenuBar = true
  @AppStorage(PairingNotifier.streamNotificationsKey) private var notifyStreamActivity = true
  @State private var notificationsDenied = false
  @State private var hostNameDraft = ""
  @State private var loadedHostName = false

  private var version: String {
    Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "–"
  }

  private var currentSavedHostName: String {
    model.config?.hostName ?? ""
  }

  private var hostNameDirty: Bool {
    hostNameDraft.trimmingCharacters(in: .whitespacesAndNewlines) != currentSavedHostName
  }

  var body: some View {
    Form {
      Section("Host") {
        LabeledContent {
          HStack(spacing: 8) {
            TextField(text: $hostNameDraft, prompt: Text(verbatim: model.computerName)) { EmptyView() }
              .labelsHidden()
              .textFieldStyle(.roundedBorder)
              .multilineTextAlignment(.leading)
              .frame(width: 210)
              .onSubmit { applyHostName() }
            if hostNameDirty {
              Button("Apply") { applyHostName() }
                .buttonStyle(.borderedProminent)
                .controlSize(.small)
                .disabled(model.phase != .running)
            }
          }
        } label: {
          Text("Host Name")
          Text("Shown in VoidLink when discovering this Mac. Leave blank to use this Mac's name.")
        }

        let currentLocale = {
          let raw = (model.config?.locale ?? "").lowercased()
          if raw.hasPrefix("zh") { return "zh" }
          if raw.hasPrefix("en") { return "en" }
          return ""
        }()
        Picker("Language", selection: Binding(
          get: { currentLocale },
          set: { value in Task { await model.setLocale(value) } }
        )) {
          Text("Follow System").tag("")
          Text(verbatim: "简体中文").tag("zh")
          Text(verbatim: "English").tag("en")
        }
        .disabled(model.phase != .running || model.config == nil)
        if model.languageChangePending {
          Text("Reopen the app to apply the new language.")
            .font(.caption)
            .foregroundStyle(.secondary)
        }
      }

      Section("Startup") {
        Toggle(isOn: Binding(get: { loginItem.isEnabled }, set: { loginItem.setEnabled($0) })) {
          Text("Open at Login")
          Text("Starts the service when you log in, and again if it quits unexpectedly.")
        }
        Toggle("Show in Menu Bar", isOn: $showInMenuBar)
        if loginItem.needsApproval {
          HStack {
            Text("Allow Sunshine Enhanced for Mac in Login Items to finish turning this on.")
              .font(.callout)
              .foregroundStyle(.secondary)
            Spacer()
            Button("Open Login Items…") {
              loginItem.openSystemSettings()
            }
          }
        }
        if loginItem.refusedByLaunchd {
          HStack {
            Text("macOS didn't start it for this build: without a developer team's signature, launchd runs only the build that turned it on. Turn it on again to run this build.")
              .font(.callout)
              .foregroundStyle(.secondary)
            Spacer()
            Button("Turn On Again") {
              loginItem.registerAgain()
            }
          }
        }
        if let error = loginItem.error {
          Text(verbatim: error)
            .font(.callout)
            .foregroundStyle(.red)
        }
      }

      Section("Notifications") {
        Toggle(isOn: $notifyStreamActivity) {
          Text("Streaming Starts and Ends")
          Text("Shows which device connected, and how long it streamed.")
        }
        if notifyStreamActivity, notificationsDenied {
          HStack {
            Text("Notifications for this app are turned off in System Settings.")
              .font(.callout)
              .foregroundStyle(.secondary)
            Spacer()
            Button("Open Settings…") {
              if let url = URL(string: "x-apple.systempreferences:com.apple.Notifications-Settings.extension") {
                NSWorkspace.shared.open(url)
              }
            }
          }
        }
      }

      Section("About") {
        HStack(spacing: 14) {
          Image(nsImage: NSApp.applicationIconImage)
            .resizable()
            .frame(width: 44, height: 44)
            .accessibilityHidden(true)
          VStack(alignment: .leading, spacing: 2) {
            Text(verbatim: "Sunshine Enhanced for Mac")
              .font(.headline)
            Text("Version \(version)")
              .font(.callout)
              .foregroundStyle(.secondary)
              .textSelection(.enabled)
            Text("Based on Sunshine and Apollo.")
              .font(.caption)
              .foregroundStyle(.secondary)
              .fixedSize(horizontal: false, vertical: true)
          }
          Spacer(minLength: 8)
          if model.checkingUpdates {
            ProgressView()
              .controlSize(.small)
          } else {
            Button("Check for Updates") {
              Task { await model.checkForUpdates(force: true) }
            }
            .controlSize(.small)
            .disabled(model.phase != .running)
          }
        }
        .padding(.vertical, 2)

        if let status = model.updateStatus {
          let latest = status.latestRelease ?? status.latestPrerelease
          HStack(spacing: 8) {
            if let latest, !latest.version.isEmpty,
               VersionComparison.isNewer(latest.version, than: status.currentVersion) {
              Image(systemName: "arrow.down.circle.fill")
                .foregroundStyle(.tint)
              Text("Update available: \(latest.version)")
                .font(.caption)
              Spacer()
              if let url = URL(string: latest.url) {
                Button("Release Notes") {
                  NSWorkspace.shared.open(url)
                }
                .controlSize(.small)
              }
            } else if status.lastCheck == .unavailable {
              // A private repository looks the same as one with no releases: never "up to date".
              Image(systemName: "exclamationmark.circle")
                .foregroundStyle(.secondary)
              Text("Can't check for updates: GitHub shows no releases for this project, which may be private.")
                .font(.caption)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
              Spacer()
            } else if status.lastCheck == .failed {
              Image(systemName: "exclamationmark.triangle.fill")
                .foregroundStyle(.orange)
              Text("Couldn't reach GitHub to check for updates.")
                .font(.caption)
                .foregroundStyle(.secondary)
              Spacer()
            } else if status.lastCheck != UpdateCheckResult.none {
              Image(systemName: "checkmark.circle.fill")
                .foregroundStyle(.green)
              Text("You're up to date.")
                .font(.caption)
                .foregroundStyle(.secondary)
              Spacer()
            }
          }
        }
      }
    }
    .settingsForm()
    .onAppear {
      loginItem.refresh()
      if !loadedHostName, let cfg = model.config {
        hostNameDraft = cfg.hostName ?? ""
        loadedHostName = true
      }
    }
    .onChange(of: model.config?.hostName) { _, newValue in
      if !hostNameDirty || !loadedHostName {
        hostNameDraft = newValue ?? ""
        loadedHostName = true
      }
    }
    .onReceive(NotificationCenter.default.publisher(for: NSApplication.didBecomeActiveNotification)) { _ in
      loginItem.refresh()
      Task { notificationsDenied = await PairingNotifier.deniedInSystemSettings() }
    }
    .task { notificationsDenied = await PairingNotifier.deniedInSystemSettings() }
  }

  private func applyHostName() {
    guard model.phase == .running, hostNameDirty else { return }
    let value = hostNameDraft.trimmingCharacters(in: .whitespacesAndNewlines)
    Task { await model.setHostName(value) }
  }
}

private struct VirtualDisplayControls: View {
  let model: AppModel
  private static let scalePresets = [100, 125, 150, 175, 200, 250, 300]
  private static let pauseTimeoutPresets = [1800, 7200, 28800, 0]

  var body: some View {
    let cfg = model.config ?? ServiceConfig()
    let disabled = model.phase != .running || !model.hostLoaded
    Picker("Default UI Scale", selection: Binding(
      get: { cfg.virtualDisplayScale < 0 ? -1 : max(cfg.virtualDisplayScale, 100) },
      set: { val in Task { await model.setDefaultScale(val) } }
    )) {
      Text("Auto").tag(-1)
      ForEach(Self.scalePresets, id: \.self) { pct in
        Text(verbatim: "\(pct)%").tag(pct)
      }
      if cfg.virtualDisplayScale >= 100, !Self.scalePresets.contains(cfg.virtualDisplayScale) {
        Text(verbatim: "\(cfg.virtualDisplayScale)%").tag(cfg.virtualDisplayScale)
      }
    }
    .disabled(disabled)

    Toggle(isOn: Binding(
      get: { cfg.keepVirtualDisplayWhilePaused },
      set: { val in Task { await model.setKeepVirtualDisplayWhilePaused(val) } }
    )) {
      Text("Keep Display While Paused")
      Text("Keeps the virtual display active if VoidLink moves to the background.")
    }
    .disabled(disabled)

    if cfg.keepVirtualDisplayWhilePaused {
      Picker("Auto-Remove After", selection: Binding(
        get: { cfg.pausedVirtualDisplayTimeoutSecs },
        set: { secs in Task { await model.setPausedVirtualDisplayTimeout(secs) } }
      )) {
        Text("30 min").tag(1800)
        Text("2 hours").tag(7200)
        Text("8 hours").tag(28800)
        Text("Never").tag(0)
        if !Self.pauseTimeoutPresets.contains(cfg.pausedVirtualDisplayTimeoutSecs) {
          Text(verbatim: Formatting.duration(Double(cfg.pausedVirtualDisplayTimeoutSecs)))
            .tag(cfg.pausedVirtualDisplayTimeoutSecs)
        }
      }
      .disabled(disabled)
    }
  }
}

/// Tab 2: Default UI Scale, HEVC/HDR, Max Bitrate, Keep Display While Paused, Display Off After Disconnect, Touch & Apple Pencil.
struct DisplaySettings: View {
  let model: AppModel
  @State private var showAdvancedEncoding: Bool
  private static let bitratePresets = [0, 20_000, 30_000, 50_000, 80_000, 100_000, 150_000, 200_000, 300_000, 500_000]
  private static let minFpsPresets = [0, 2, 10, 20, 30, 60]
  private static let isLaptop = MacModel.isLaptop()
  private static let usesVirtualTouchscreen = MacModel.usesVirtualTouchscreen()

  init(model: AppModel, initialShowAdvanced: Bool = false) {
    self.model = model
    _showAdvancedEncoding = State(initialValue: initialShowAdvanced)
  }

  private var cfg: ServiceConfig { model.config ?? ServiceConfig() }

  var body: some View {
    let disabled = model.phase != .running || model.config == nil

    Form {
      Section("Virtual Display") {
        VirtualDisplayControls(model: model)

        if Self.isLaptop {
          Toggle(isOn: Binding(
            get: { cfg.lidCloseEndsStreams },
            set: { val in Task { await model.setLidCloseEndsStreams(val) } }
          )) {
            Text("End Streams When Lid Closes")
            Text("Stops active streams automatically when you close your MacBook lid.")
          }
          .disabled(disabled)
        }

        Toggle(isOn: Binding(
          get: { cfg.displayOffOnClientDisconnect },
          set: { val in Task { await model.setDisplayOffOnClientDisconnect(val) } }
        )) {
          Text("Turn Off Display When Device Disconnects")
          Text("When the last device disconnects, turns this Mac's display off after 10 seconds unless someone uses this Mac.")
        }
        .disabled(disabled)
      }

      Section("Video Encoding") {
        Picker("HEVC & HDR", selection: Binding(
          get: { cfg.hevcMode },
          set: { val in Task { await model.setHevcMode(val) } }
        )) {
          Text("Auto (incl. HDR)").tag(0)
          Text("HEVC SDR Only").tag(2)
          Text("H.264 Only").tag(1)
          if cfg.hevcMode == 3 {
            Text("HEVC Main10 HDR").tag(3)
          }
        }
        .disabled(disabled)

        Picker(selection: Binding(
          get: { cfg.maxBitrateKbps },
          set: { val in Task { await model.setMaxBitrateKbps(val) } }
        )) {
          Text("Unlimited").tag(0)
          Text(verbatim: "20 Mbps").tag(20_000)
          Text(verbatim: "30 Mbps").tag(30_000)
          Text(verbatim: "50 Mbps").tag(50_000)
          Text(verbatim: "80 Mbps").tag(80_000)
          Text(verbatim: "100 Mbps").tag(100_000)
          Text(verbatim: "150 Mbps").tag(150_000)
          Text(verbatim: "200 Mbps").tag(200_000)
          Text(verbatim: "300 Mbps").tag(300_000)
          Text(verbatim: "500 Mbps").tag(500_000)
          if cfg.maxBitrateKbps > 0, !Self.bitratePresets.contains(cfg.maxBitrateKbps) {
            Text(verbatim: "\(cfg.maxBitrateKbps / 1000) Mbps").tag(cfg.maxBitrateKbps)
          }
        } label: {
          Text("Max Bitrate")
          Text("Also sets the live bitrate slider's upper limit (50 Mbps when unlimited).")
        }
        .disabled(disabled)

        Toggle(isOn: Binding(
          get: { cfg.vtRealtime },
          set: { val in Task { await model.setVtRealtime(val) } }
        )) {
          Text("Real-Time Hardware Encoding")
          Text("Prioritizes low-latency VideoToolbox frame delivery.")
        }
        .disabled(disabled)

        DisclosureGroup(isExpanded: $showAdvancedEncoding) {
          Picker("AV1 Mode", selection: Binding(
            get: { cfg.av1Mode },
            set: { val in Task { await model.setAv1Mode(val) } }
          )) {
            Text("Auto (incl. HDR)").tag(0)
            Text("AV1 SDR Only").tag(2)
            Text("Disabled").tag(1)
            if cfg.av1Mode == 3 {
              Text("AV1 Main10 HDR").tag(3)
            }
          }
          .disabled(disabled)

          Picker("H.264 Entropy Coder", selection: Binding(
            get: { ["auto", "cabac", "cavlc"].contains(cfg.vtCoder) ? cfg.vtCoder : "auto" },
            set: { val in Task { await model.setVtCoder(val) } }
          )) {
            Text("Auto").tag("auto")
            Text(verbatim: "CABAC").tag("cabac")
            Text(verbatim: "CAVLC").tag("cavlc")
          }
          .disabled(disabled)

          Picker("Software Fallback", selection: Binding(
            get: { ["auto", "disabled", "allowed", "forced"].contains(cfg.vtSoftware) ? cfg.vtSoftware : "auto" },
            set: { val in Task { await model.setVtSoftware(val) } }
          )) {
            Text("Auto").tag("auto")
            Text("Disabled").tag("disabled")
            Text("Allowed").tag("allowed")
            Text("Forced").tag("forced")
          }
          .disabled(disabled)

          Picker("Minimum Idle FPS", selection: Binding(
            get: { cfg.minimumFpsTarget },
            set: { val in Task { await model.setMinimumFpsTarget(val) } }
          )) {
            Text("Auto").tag(0)
            ForEach(Self.minFpsPresets.filter { $0 > 0 }, id: \.self) { fps in
              Text(verbatim: "\(fps) fps").tag(fps)
            }
            if !Self.minFpsPresets.contains(cfg.minimumFpsTarget) {
              Text(verbatim: "\(cfg.minimumFpsTarget) fps").tag(cfg.minimumFpsTarget)
            }
          }
          .disabled(disabled)
        } label: {
          Text("Advanced VideoToolbox Options")
        }
      }

      Section("Input") {
        Toggle(isOn: Binding(
          get: { cfg.nativePenTouch },
          set: { val in Task { await model.setNativePenTouch(val) } }
        )) {
          Text("Enable Touch & Apple Pencil")
          Text("Advertises native touch and Apple Pencil input to VoidLink.")
        }
        .disabled(disabled)

        Toggle(isOn: Binding(
          get: { cfg.highResolutionScrolling },
          set: { val in Task { await model.setHighResolutionScrolling(val) } }
        )) {
          Text("High-Resolution Scrolling")
          Text("Forwards smooth trackpad and high-precision wheel scrolling.")
        }
        .disabled(disabled)

        LabeledContent {
          HStack(spacing: 10) {
            Toggle("Mouse", isOn: Binding(
              get: { cfg.enableMouse },
              set: { val in Task { await model.setEnableMouse(val) } }
            ))
            Toggle("Keyboard", isOn: Binding(
              get: { cfg.enableKeyboard },
              set: { val in Task { await model.setEnableKeyboard(val) } }
            ))
          }
          .toggleStyle(.checkbox)
          .disabled(disabled)
        } label: {
          Text("Global Input Devices")
          Text("Applies to all paired devices.")
        }

        LabeledContent("Touch Path") {
          Text(verbatim: Self.usesVirtualTouchscreen
               ? String(localized: "Virtual touchscreen (SunshineEnhancedTouch)")
               : String(localized: "Screen coordinates (gesture emulation)"))
            .foregroundStyle(.secondary)
        }
      }
    }
    .formStyle(.grouped)
    .scrollDisabled(!showAdvancedEncoding)
    .scrollIndicators(showAdvancedEncoding ? .automatic : .hidden)
    .frame(maxHeight: showAdvancedEncoding ? 640 : nil)
  }
}

/// Tab 3: Audio & Microphone streaming toggles and Virtual Audio HAL driver status.
struct AudioSettings: View {
  let model: AppModel
  @State private var copiedInstall = false

  private var cfg: ServiceConfig { model.config ?? ServiceConfig() }

  var body: some View {
    let disabled = model.phase != .running || model.config == nil

    Form {
      Section("Streaming Audio") {
        Toggle(isOn: Binding(
          get: { cfg.streamAudio },
          set: { val in Task { await model.setStreamAudio(val) } }
        )) {
          Text("Stream Mac Audio to Client")
          Text("Sends your Mac's system audio to the connected device.")
        }
        .disabled(disabled)

        Toggle(isOn: Binding(
          get: { cfg.streamMicrophone },
          set: { val in Task { await model.setStreamMicrophone(val) } }
        )) {
          Text("Stream Client Microphone to Mac")
          Text("Routes the iPad's microphone into macOS as a virtual input.")
        }
        .disabled(disabled)

        Picker("Audio Format", selection: Binding(
          get: { ["opus", "ac3", "eac3"].contains(cfg.audioFormat) ? cfg.audioFormat : "opus" },
          set: { val in Task { await model.setAudioFormat(val) } }
        )) {
          Text(verbatim: "Opus").tag("opus")
          Text(verbatim: "AC-3").tag("ac3")
          Text(verbatim: "E-AC-3").tag("eac3")
        }
        .disabled(disabled)

        Toggle(isOn: Binding(
          get: { cfg.highQualityAudio },
          set: { val in Task { await model.setHighQualityAudio(val) } }
        )) {
          Text("High-Quality Audio")
          Text("Raises Dolby AC-3 / E-AC-3 bitrate (applies only when Dolby Audio is selected).")
        }
        .disabled(disabled || cfg.audioFormat == "opus")

        Toggle(isOn: Binding(
          get: { cfg.keepSinkDefault },
          set: { val in Task { await model.setKeepSinkDefault(val) } }
        )) {
          Text("Keep Mac Default Output")
          Text("Leaves macOS system default speakers unchanged while streaming.")
        }
        .disabled(disabled)
      }

      Section("Virtual Audio Drivers") {
        LabeledContent("Virtual Speaker") {
          driverStatusBadge(installed: model.audioDrivers.virtualSpeakerInstalled)
        }
        LabeledContent("Virtual Microphone") {
          driverStatusBadge(installed: model.audioDrivers.virtualMicrophoneInstalled)
        }
        if !(model.audioDrivers.virtualSpeakerInstalled && model.audioDrivers.virtualMicrophoneInstalled) {
          HStack(spacing: 8) {
            Text("Install the virtual audio drivers to route audio cleanly.")
              .font(.caption)
              .foregroundStyle(.secondary)
            Spacer()
            if AudioDriverStatus.hasBundledDrivers() {
              if model.installingAudioDrivers {
                ProgressView()
                  .controlSize(.small)
              }
              Button("Install Drivers…") {
                Task { await model.installBundledAudioDrivers() }
              }
              .buttonStyle(.borderedProminent)
              .controlSize(.small)
              .disabled(model.installingAudioDrivers)
            }
            Button(copiedInstall ? String(localized: "Copied") : String(localized: "Copy Install Command")) {
              copyToPasteboard(AudioDriverStatus.installCommand())
              copiedInstall = true
              Task {
                try? await Task.sleep(for: .seconds(1.5))
                copiedInstall = false
              }
            }
            .controlSize(.small)
          }
        } else if model.audioDrivers.needsUpdate {
          HStack(spacing: 8) {
            Text("Update drivers so virtual audio devices hide automatically when not streaming.")
              .font(.caption)
              .foregroundStyle(.secondary)
            Spacer()
            if AudioDriverStatus.hasBundledDrivers() {
              if model.installingAudioDrivers {
                ProgressView()
                  .controlSize(.small)
              }
              Button("Update Drivers…") {
                Task { await model.installBundledAudioDrivers() }
              }
              .buttonStyle(.borderedProminent)
              .controlSize(.small)
              .disabled(model.installingAudioDrivers)
            }
            Button(copiedInstall ? String(localized: "Copied") : String(localized: "Copy Install Command")) {
              copyToPasteboard(AudioDriverStatus.installCommand())
              copiedInstall = true
              Task {
                try? await Task.sleep(for: .seconds(1.5))
                copiedInstall = false
              }
            }
            .controlSize(.small)
          }
        } else {
          Text("Virtual audio devices appear automatically while streaming and hide when idle.")
            .font(.caption)
            .foregroundStyle(.secondary)
        }
      }
    }
    .settingsForm()
    .onAppear { Task { await model.refreshPermissions() } }
  }

  @ViewBuilder private func driverStatusBadge(installed: Bool) -> some View {
    if installed {
      Label("Installed", systemImage: "checkmark.circle.fill")
        .foregroundStyle(.green)
    } else {
      Label("Not Installed", systemImage: "exclamationmark.triangle.fill")
        .foregroundStyle(.orange)
    }
  }
}

/// Tab 4: USB Wired Streaming, IPv6, Base Port with range validation, and derived Router Ports.
struct NetworkSettings: View {
  let model: AppModel
  @State private var portDraft = ""
  @State private var loadedPort = false
  @State private var externalIPDraft = ""
  @State private var loadedExternalIP = false
  @State private var copiedPorts = false
  @State private var showAdvancedNetwork = false

  private static let fecPresets = [0, 10, 20, 35, 50]

  private var cfg: ServiceConfig { model.config ?? ServiceConfig() }

  private var externalIPDirty: Bool {
    externalIPDraft.trimmingCharacters(in: .whitespacesAndNewlines) != (cfg.externalIP ?? "")
  }

  private var parsedPort: Int? {
    Int(portDraft.trimmingCharacters(in: .whitespacesAndNewlines))
  }

  private var portValid: Bool {
    guard let p = parsedPort else { return false }
    return ServiceConfig.validPortRange.contains(p)
  }

  private var portDirty: Bool {
    guard let p = parsedPort else { return !portDraft.isEmpty }
    return p != cfg.basePort
  }

  var body: some View {
    let disabled = model.phase != .running || model.config == nil
    let base = cfg.basePort
    let tcpPorts = "\(base - 5), \(base), \(base + 21)"
    let udpPorts = "\(base + 9)–\(base + 12)"

    Form {
      Section("Connections") {
        Toggle(isOn: Binding(
          get: { cfg.usbWiredStreaming },
          set: { val in Task { await model.setUSBWiredStreaming(val) } }
        )) {
          Text("USB Wired Streaming")
          Text("Allows low-latency streaming over a USB cable. Restart required.")
        }
        .disabled(disabled)

        Toggle(isOn: Binding(
          get: { cfg.ipv6Enabled },
          set: { val in Task { await model.setIPv6Enabled(val) } }
        )) {
          Text("Allow IPv6 Connections")
          Text("Listens on both IPv4 and IPv6 addresses. Restart required.")
        }
        .disabled(disabled)

        Toggle(isOn: Binding(
          get: { cfg.enableDiscovery },
          set: { val in Task { await model.setEnableDiscovery(val) } }
        )) {
          Text("Local Network Discovery")
          Text("Advertises this Mac automatically via Bonjour in VoidLink.")
        }
        .disabled(disabled)

        Toggle(isOn: Binding(
          get: { cfg.upnp },
          set: { val in Task { await model.setUPnP(val) } }
        )) {
          Text("Automatic Port Mapping (UPnP)")
          Text("Forwards streaming ports automatically on compatible routers. Restart required.")
        }
        .disabled(disabled)

        LabeledContent("Base Port") {
          HStack(spacing: 8) {
            TextField(text: $portDraft, prompt: Text(verbatim: "47989")) { EmptyView() }
              .labelsHidden()
              .textFieldStyle(.roundedBorder)
              .monospacedDigit()
              .frame(width: 84)
              .disabled(disabled)
              .onSubmit { applyPort() }
            if portDirty {
              Button("Apply") { applyPort() }
                .buttonStyle(.borderedProminent)
                .controlSize(.small)
                .disabled(disabled || !portValid)
            }
          }
        }
        if portDirty, !portValid {
          Text("Port must be between 1029 and 65514.")
            .font(.caption)
            .foregroundStyle(.red)
        }
      }

      Section("Router Ports") {
        LabeledContent("TCP") {
          Text(verbatim: tcpPorts)
            .monospaced()
            .foregroundStyle(.secondary)
            .textSelection(.enabled)
        }
        LabeledContent("UDP") {
          VStack(alignment: .trailing, spacing: 2) {
            Text(verbatim: udpPorts)
              .monospaced()
              .foregroundStyle(.secondary)
              .textSelection(.enabled)
            Text("Includes microphone on \(String(base + 12))")
              .font(.caption)
              .foregroundStyle(.tertiary)
          }
        }
        HStack {
          Text("Keep the local management port (\(String(base + 1))) private; do not forward it on your router.")
            .font(.caption)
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
          .controlSize(.small)
        }
      }

      Section {
        DisclosureGroup(isExpanded: $showAdvancedNetwork) {
          Picker("FEC Packet Protection", selection: Binding(
            get: { cfg.fecPercentage },
            set: { val in Task { await model.setFecPercentage(val) } }
          )) {
            Text("Off").tag(0)
            ForEach(Self.fecPresets.filter { $0 > 0 }, id: \.self) { pct in
              Text(verbatim: "\(pct)%").tag(pct)
            }
            if !Self.fecPresets.contains(cfg.fecPercentage) {
              Text(verbatim: "\(cfg.fecPercentage)%").tag(cfg.fecPercentage)
            }
          }
          .disabled(disabled)

          Toggle(isOn: Binding(
            get: { cfg.hostAdaptivePacing },
            set: { val in Task { await model.setHostAdaptivePacing(val) } }
          )) {
            Text("Adaptive Packet Pacing")
            Text("Smooths outgoing video bursts on congested Wi-Fi.")
          }
          .disabled(disabled)

          Picker("LAN Encryption", selection: Binding(
            get: { cfg.lanEncryptionMode },
            set: { val in Task { await model.setLanEncryptionMode(val) } }
          )) {
            Text("Disabled").tag(0)
            Text("Opportunistic").tag(1)
            Text("Mandatory").tag(2)
          }
          .disabled(disabled)

          Picker("WAN Encryption", selection: Binding(
            get: { cfg.wanEncryptionMode },
            set: { val in Task { await model.setWanEncryptionMode(val) } }
          )) {
            Text("Disabled").tag(0)
            Text("Opportunistic").tag(1)
            Text("Mandatory").tag(2)
          }
          .disabled(disabled)

          Toggle(isOn: Binding(
            get: { cfg.enablePairing },
            set: { val in Task { await model.setEnablePairing(val) } }
          )) {
            Text("Allow New Device Pairing")
            Text("Turn off on public networks to ignore incoming pairing requests.")
          }
          .disabled(disabled)

          LabeledContent("External Address") {
            HStack(spacing: 8) {
              TextField(text: $externalIPDraft, prompt: Text(verbatim: "203.0.113.10")) { EmptyView() }
                .labelsHidden()
                .textFieldStyle(.roundedBorder)
                .frame(width: 160)
                .disabled(disabled)
                .onSubmit { applyExternalIP() }
              if externalIPDirty {
                Button("Apply") { applyExternalIP() }
                  .buttonStyle(.borderedProminent)
                  .controlSize(.small)
                  .disabled(disabled)
              }
            }
          }
        } label: {
          Text("Advanced Network & Security")
        }
      }
    }
    .formStyle(.grouped)
    .scrollDisabled(!showAdvancedNetwork)
    .scrollIndicators(showAdvancedNetwork ? .automatic : .hidden)
    .frame(maxHeight: showAdvancedNetwork ? 580 : nil)
    .onAppear {
      if !loadedPort, let cfg = model.config {
        portDraft = String(cfg.basePort)
        loadedPort = true
      }
      if !loadedExternalIP, let cfg = model.config {
        externalIPDraft = cfg.externalIP ?? ""
        loadedExternalIP = true
      }
    }
    .onChange(of: model.config?.basePort) { _, newValue in
      if let newValue, (!portDirty || !loadedPort) {
        portDraft = String(newValue)
        loadedPort = true
      }
    }
    .onChange(of: model.config?.externalIP) { _, newValue in
      if !externalIPDirty || !loadedExternalIP {
        externalIPDraft = newValue ?? ""
        loadedExternalIP = true
      }
    }
  }

  private func applyPort() {
    guard model.phase == .running, portValid, let port = parsedPort, port != cfg.basePort else { return }
    Task { await model.setBasePort(port) }
  }

  private func applyExternalIP() {
    guard model.phase == .running, externalIPDirty else { return }
    Task { await model.setExternalIP(externalIPDraft) }
  }
}

/// Tab 5: Honest macOS System Permissions + Restart Service and Configuration Folder.
struct PrivacyMoreSettings: View {
  let model: AppModel

  private var cfg: ServiceConfig { model.config ?? ServiceConfig() }

  private var audioPrivacyPane: MacPrivacyPane {
    (cfg.audioSink ?? "").isEmpty ? .screenRecording : .microphone
  }

  var body: some View {
    Form {
      Section("macOS Permissions") {
        permissionRow(title: "Screen Recording", state: model.permissions.screenRecording, pane: .screenRecording)
        permissionRow(title: "System Audio Recording", state: model.permissions.systemAudio, pane: audioPrivacyPane)
        permissionRow(title: "Accessibility", state: model.permissions.accessibility, pane: .accessibility)
        permissionRow(title: "Local Network", state: model.permissions.localNetwork, pane: .localNetwork)
      }

      Section("Maintenance") {
        if model.canControlService {
          LabeledContent("Service") {
            Button("Restart Service") {
              model.requestServiceRestart()
            }
            .disabled(model.phase != .running)
          }
        }

        LabeledContent("Configuration Folder") {
          Button("Open Folder…") {
            let configDir = AppLanguage.serviceConfigFile(environment: ProcessInfo.processInfo.environment)
              .deletingLastPathComponent()
            try? FileManager.default.createDirectory(at: configDir, withIntermediateDirectories: true)
            NSWorkspace.shared.open(configDir)
          }
        }
      }
    }
    .settingsForm()
    .onAppear { Task { await model.refreshPermissions() } }
    .onReceive(NotificationCenter.default.publisher(for: NSApplication.didBecomeActiveNotification)) { _ in
      Task { await model.refreshPermissions() }
    }
  }

  private func permissionRow(title: LocalizedStringKey, state: PermissionState, pane: MacPrivacyPane) -> some View {
    LabeledContent(title) {
      HStack(spacing: 10) {
        permissionBadge(state)
        Button("Open Settings…") {
          pane.open()
        }
        .controlSize(.small)
      }
    }
  }

  @ViewBuilder private func permissionBadge(_ state: PermissionState) -> some View {
    switch state {
    case .granted:
      Label("Allowed", systemImage: "checkmark.circle.fill")
        .foregroundStyle(.green)
    case .denied:
      Label("Not Allowed", systemImage: "exclamationmark.triangle.fill")
        .foregroundStyle(.orange)
    case .systemManaged:
      Text("Managed by macOS")
        .foregroundStyle(.secondary)
    case .unknown:
      Text("Unknown")
        .foregroundStyle(.secondary)
    }
  }
}

private extension View {
  /// Grouped macOS Settings form sized to fit its tab without showing spurious scrollbars from
  /// subpixel height rounding when no scrolling is needed.
  func settingsForm() -> some View {
    formStyle(.grouped)
      .scrollDisabled(true)
      .scrollIndicators(.hidden)
  }
}
