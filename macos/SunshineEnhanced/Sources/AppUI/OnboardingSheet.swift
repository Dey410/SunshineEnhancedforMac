import HostKit
import SwiftUI

/// Native 4-step macOS Setup Guide for first-time permissions, virtual audio drivers,
/// connection methods, and pairing your first device.
public struct OnboardingSheet: View {
  let model: AppModel
  @Environment(\.dismiss) private var dismiss
  @State private var step = 0

  public init(model: AppModel, initialStep: Int = 0) {
    self.model = model
    _step = State(initialValue: max(0, min(initialStep, 3)))
  }

  private var audioDriversReady: Bool {
    model.audioDrivers.virtualSpeakerInstalled && model.audioDrivers.virtualMicrophoneInstalled
  }

  public var body: some View {
    VStack(alignment: .leading, spacing: 16) {
      // Header + step pills
      HStack {
        VStack(alignment: .leading, spacing: 2) {
          Text("Setup Guide")
            .font(.headline)
          Text("Step \(step + 1) of 4")
            .font(.caption)
            .foregroundStyle(.secondary)
        }
        Spacer()
        HStack(spacing: 6) {
          ForEach(0..<4, id: \.self) { idx in
            Circle()
              .fill(idx == step ? Color.accentColor : Color.secondary.opacity(0.3))
              .frame(width: 7, height: 7)
          }
        }
      }

      Divider()

      Group {
        switch step {
        case 0: permissionsStep
        case 1: audioStep
        case 2: connectionStep
        default: pairingStep
        }
      }
      .frame(maxWidth: .infinity, minHeight: 270, alignment: .topLeading)

      Divider()

      HStack {
        Button("Close") { dismiss() }
          .keyboardShortcut(.cancelAction)

        Spacer()

        if step > 0 {
          Button("Back") { step -= 1 }
        }

        if step < 3 {
          Button("Continue") { step += 1 }
            .buttonStyle(.borderedProminent)
            .keyboardShortcut(.defaultAction)
        } else {
          Button("Done") { dismiss() }
            .buttonStyle(.borderedProminent)
            .keyboardShortcut(.defaultAction)
        }
      }
    }
    .padding(22)
    .frame(width: 540)
    .task {
      await model.refreshPermissions()
    }
    .onDisappear {
      model.markOnboardingSeen()
    }
  }

  private var permissionsStep: some View {
    VStack(alignment: .leading, spacing: 12) {
      HStack {
        VStack(alignment: .leading, spacing: 2) {
          Text("Grant macOS Permissions")
            .font(.title3.weight(.semibold))
          Text("Required so your Mac can capture displays, deliver touch/Apple Pencil input, and recognize home Wi-Fi.")
            .font(.callout)
            .foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
        }
        Spacer()
        Button("Re-check") {
          Task { await model.refreshPermissions() }
        }
        .controlSize(.small)
      }

      SurfaceCard(padding: 0) {
        permRow("Screen Recording", state: model.permissions.screenRecording, pane: .screenRecording)
        Divider().padding(.leading, 14)
        permRow("Accessibility", state: model.permissions.accessibility, pane: .accessibility)
        Divider().padding(.leading, 14)
        permRow("Local Network", state: model.permissions.localNetwork, pane: .localNetwork)
        Divider().padding(.leading, 14)
        permRow("System Audio Recording", state: model.permissions.systemAudio,
                pane: (model.config?.audioSink ?? "").isEmpty ? .screenRecording : .microphone)
      }
    }
  }

  private var audioStep: some View {
    VStack(alignment: .leading, spacing: 12) {
      Text("Virtual Audio Drivers")
        .font(.title3.weight(.semibold))
      Text("Virtual Speaker routes Mac audio cleanly to your iPad; Virtual Microphone sends your iPad's mic back to macOS.")
        .font(.callout)
        .foregroundStyle(.secondary)
        .fixedSize(horizontal: false, vertical: true)

      SurfaceCard(padding: 0) {
        HStack {
          Text("Virtual Speaker").font(.callout)
          Spacer()
          driverStatus(model.audioDrivers.virtualSpeakerInstalled, needsUpdate: model.audioDrivers.needsUpdate)
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
        Divider().padding(.leading, 14)
        HStack {
          Text("Virtual Microphone").font(.callout)
          Spacer()
          driverStatus(model.audioDrivers.virtualMicrophoneInstalled, needsUpdate: model.audioDrivers.needsUpdate)
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
      }

      if !audioDriversReady || model.audioDrivers.needsUpdate {
        if audioDriversReady && model.audioDrivers.needsUpdate {
          Text("Update drivers so virtual audio devices hide automatically when not streaming.")
            .font(.caption)
            .foregroundStyle(.secondary)
        }
        HStack(spacing: 10) {
          if AudioDriverStatus.hasBundledDrivers() {
            Button(audioDriversReady ? String(localized: "Update Drivers…") : String(localized: "Install Drivers…")) {
              Task { await model.installBundledAudioDrivers() }
            }
            .buttonStyle(.borderedProminent)
            .disabled(model.installingAudioDrivers)
            if model.installingAudioDrivers {
              ProgressView().controlSize(.small)
            }
          }
          Button("Copy Install Command") {
            copyToPasteboard(AudioDriverStatus.installCommand())
          }
        }
      }
    }
  }

  private var connectionStep: some View {
    let cfg = model.config ?? ServiceConfig()
    let disabled = model.phase != .running || model.config == nil

    return VStack(alignment: .leading, spacing: 12) {
      Text("Choose How You Connect")
        .font(.title3.weight(.semibold))
      Text("Desktop (Auto) extends your Mac display over USB or home Wi-Fi, and replaces the main display when away.")
        .font(.callout)
        .foregroundStyle(.secondary)
        .fixedSize(horizontal: false, vertical: true)

      ArrangementDiagram(
        mode: .extend,
        size: .compact,
        physicalLabel: model.displayLayout.primaryPhysicalNode?.label,
        clientLabel: "iPad"
      )

      SurfaceCard(padding: 0) {
        HStack {
          Text("LAN Address")
            .font(.callout)
          Spacer(minLength: 8)
          if let lan = model.addresses.lanIPv4 {
            CopyableAddressPill(title: "LAN", address: lan)
          } else {
            Text("Unavailable")
              .font(.callout)
              .foregroundStyle(.secondary)
          }
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 9)

        Divider().padding(.leading, 14)

        HStack(spacing: 12) {
          VStack(alignment: .leading, spacing: 2) {
            Text("USB Wired Streaming")
              .font(.callout)
            Text("Allows low-latency streaming over a USB cable. Restart required.")
              .font(.caption)
              .foregroundStyle(.secondary)
          }
          Spacer(minLength: 8)
          Toggle("USB Wired Streaming", isOn: Binding(
            get: { cfg.usbWiredStreaming },
            set: { val in Task { await model.setUSBWiredStreaming(val) } }
          ))
          .toggleStyle(.switch)
          .labelsHidden()
          .disabled(disabled)
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 9)
      }
    }
  }

  private var pairingStep: some View {
    VStack(alignment: .leading, spacing: 12) {
      Text("Pair Your Device")
        .font(.title3.weight(.semibold))
      Text("Open VoidLink on your iPad, tap \(model.hostName) to display a 4-digit PIN, then enter it here.")
        .font(.callout)
        .foregroundStyle(.secondary)
        .fixedSize(horizontal: false, vertical: true)

      SurfaceCard(padding: 14) {
        HStack(spacing: 12) {
          Image(systemName: model.clients.isEmpty ? "lock.ipad" : "checkmark.circle.fill")
            .font(.title2)
            .foregroundStyle(model.clients.isEmpty ? Color.accentColor : Color.green)
          VStack(alignment: .leading, spacing: 2) {
            Text(model.clients.isEmpty
                 ? String(localized: "No paired devices yet")
                 : String(localized: "\(model.clients.count) paired devices ready"))
              .font(.callout.weight(.semibold))
            Text("You can pair additional devices or generate a 3-minute remote OTP code anytime.")
              .font(.caption)
              .foregroundStyle(.secondary)
          }
          Spacer()
          Button("Pair Device…") {
            dismiss()
            Task { @MainActor in
              try? await Task.sleep(for: .milliseconds(220))
              model.openPairingFlow()
            }
          }
          .buttonStyle(.borderedProminent)
          .disabled(model.phase != .running)
        }
      }
    }
  }

  private func permRow(_ title: LocalizedStringKey, state: PermissionState, pane: MacPrivacyPane) -> some View {
    HStack {
      Text(title).font(.callout)
      Spacer()
      switch state {
      case .granted:
        Label("Allowed", systemImage: "checkmark").font(.callout).foregroundStyle(.green)
      case .denied:
        HStack(spacing: 8) {
          Text("Not Allowed").font(.callout).foregroundStyle(.orange)
          Button("Open Settings…") { pane.open() }.controlSize(.small)
        }
      case .systemManaged:
        Text("Managed by macOS").font(.callout).foregroundStyle(.secondary)
      case .unknown:
        Text("Unknown").font(.callout).foregroundStyle(.secondary)
      }
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 10)
  }

  @ViewBuilder private func driverStatus(_ installed: Bool, needsUpdate: Bool = false) -> some View {
    if installed && needsUpdate {
      Text("Update Available").font(.callout).foregroundStyle(.orange)
    } else if installed {
      Label("Installed", systemImage: "checkmark").font(.callout).foregroundStyle(.green)
    } else {
      Text("Not Installed").font(.callout).foregroundStyle(.orange)
    }
  }
}
