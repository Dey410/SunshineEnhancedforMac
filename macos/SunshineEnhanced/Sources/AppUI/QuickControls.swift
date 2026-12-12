import HostKit
import SwiftUI

/// What people switch between streams, on Home and in the menu bar panel. Neither shows it during
/// a stream, which keeps the audio settings it started with.
enum QuickSwitch: CaseIterable, Identifiable {
  case keepAwake, macAudio, microphone

  var id: Self { self }

  var title: String {
    switch self {
    case .keepAwake: String(localized: "Keep Mac Awake")
    case .macAudio: String(localized: "Mac Audio")
    case .microphone: String(localized: "Device Microphone")
    }
  }

  var detail: String {
    switch self {
    case .keepAwake: String(localized: "No sleep when idle")
    case .macAudio: String(localized: "Plays on the device")
    case .microphone: String(localized: "Used as Mac input")
    }
  }

  var help: String {
    switch self {
    case .keepAwake:
      String(localized: "Keeps this Mac from sleeping when idle, so devices can connect. The display can still turn off.")
    case .macAudio: String(localized: "Sends your Mac's system audio to the connected device.")
    case .microphone: String(localized: "Routes the iPad's microphone into macOS as a virtual input.")
    }
  }

  var symbol: String {
    switch self {
    case .keepAwake: "cup.and.saucer.fill"
    case .macAudio: "speaker.wave.2.fill"
    case .microphone: "mic.fill"
    }
  }

  @MainActor
  func isOn(in model: AppModel) -> Binding<Bool> {
    switch self {
    case .keepAwake:
      Binding(get: { model.keepsMacAwake }, set: { model.setKeepsMacAwake($0) })
    case .macAudio:
      Binding(get: { model.config?.streamAudio ?? false }, set: { on in Task { await model.setStreamAudio(on) } })
    case .microphone:
      Binding(get: { model.config?.streamMicrophone ?? false },
              set: { on in Task { await model.setStreamMicrophone(on) } })
    }
  }

  /// The audio switches are settings of the service, which have to be read first.
  @MainActor
  func isDisabled(in model: AppModel) -> Bool {
    self != .keepAwake && model.config == nil
  }

  /// Why it does nothing although it is on.
  @MainActor
  func problem(in model: AppModel) -> String? {
    guard self == .microphone, model.config?.streamMicrophone == true,
          !model.audioDrivers.virtualMicrophoneInstalled else { return nil }
    return String(localized: "Audio drivers not installed")
  }
}

/// The switch's symbol in a circle that lights up while it is on.
struct QuickSwitchIcon: View {
  let item: QuickSwitch
  let isOn: Bool

  var body: some View {
    Image(systemName: item.symbol)
      .font(.system(size: 13, weight: .medium))
      .foregroundStyle(isOn ? AnyShapeStyle(.white) : AnyShapeStyle(.secondary))
      .frame(width: 30, height: 30)
      .background(isOn ? AnyShapeStyle(Color.accentColor) : AnyShapeStyle(.quaternary), in: .circle)
      .accessibilityHidden(true)
  }
}

/// Home's row of switches.
struct QuickControls: View {
  let model: AppModel

  var body: some View {
    VStack(alignment: .leading, spacing: 8) {
      Text("Quick Controls")
        .font(.subheadline.weight(.semibold))
        .foregroundStyle(.secondary)
        .padding(.horizontal, 2)

      SurfaceCard(padding: 0) {
        HStack(spacing: 0) {
          ForEach(QuickSwitch.allCases) { item in
            if item != QuickSwitch.allCases.first {
              Divider()
            }
            cell(item)
          }
        }
        .fixedSize(horizontal: false, vertical: true)
      }
      .clipShape(.rect(cornerRadius: 14))
    }
  }

  private func cell(_ item: QuickSwitch) -> some View {
    let isOn = item.isOn(in: model)
    let problem = item.problem(in: model)
    return Toggle(isOn: isOn) {
      HStack(spacing: 10) {
        QuickSwitchIcon(item: item, isOn: isOn.wrappedValue)
        VStack(alignment: .leading, spacing: 1) {
          Text(verbatim: item.title)
            .font(.callout.weight(.medium))
          Text(verbatim: problem ?? item.detail)
            .font(.caption)
            .foregroundStyle(problem == nil ? AnyShapeStyle(.secondary) : AnyShapeStyle(.orange))
        }
        .lineLimit(1)
      }
    }
    .toggleStyle(WholeCellToggleStyle())
    .disabled(item.isDisabled(in: model))
    .help(item.help)
  }
}

/// A switch that a click anywhere in its cell flips.
private struct WholeCellToggleStyle: ToggleStyle {
  func makeBody(configuration: Configuration) -> some View {
    Button {
      configuration.isOn.toggle()
    } label: {
      HStack(spacing: 8) {
        configuration.label
        Spacer(minLength: 0)
        Toggle(isOn: configuration.$isOn) { EmptyView() }
          .toggleStyle(.switch)
          .controlSize(.mini)
          .labelsHidden()
          .allowsHitTesting(false)
      }
      .padding(.horizontal, 14)
      .padding(.vertical, 11)
      .frame(maxWidth: .infinity, alignment: .leading)
    }
    .buttonStyle(HoverHighlightButtonStyle())
    .accessibilityRepresentation {
      Toggle(isOn: configuration.$isOn) { configuration.label }
    }
  }
}
