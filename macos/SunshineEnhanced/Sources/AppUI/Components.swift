import AppKit
import HostKit
import SwiftUI

extension StatusSummary.Tone {
  /// The status light's colour.
  public var color: Color {
    switch self {
    case .running: .green
    case .streaming: .accentColor
    case .paused: .orange
    case .busy: .orange
    case .stopped: .secondary
    case .problem: .red
    }
  }
}

/// The small status light beside the service's state.
struct StatusDot: View {
  let tone: StatusSummary.Tone
  var size: CGFloat = 8

  var body: some View {
    Circle()
      .fill(tone.color)
      .frame(width: size, height: size)
      .accessibilityHidden(true)
  }
}

/// Opens a macOS System Settings › Privacy & Security pane directly.
public enum MacPrivacyPane: String, Sendable {
  case screenRecording = "Privacy_ScreenCapture"
  case accessibility = "Privacy_Accessibility"
  case localNetwork = "Privacy_LocalNetwork"
  case microphone = "Privacy_Microphone"

  public var url: URL {
    URL(string: "x-apple.systempreferences:com.apple.preference.security?\(rawValue)")!
  }

  @MainActor
  public func open() {
    NSWorkspace.shared.open(url)
  }
}

/// Copies text to the macOS general pasteboard.
@MainActor
func copyToPasteboard(_ text: String) {
  let pasteboard = NSPasteboard.general
  pasteboard.clearContents()
  pasteboard.setString(text, forType: .string)
}

/// Compact pill showing an address (`LAN 192.168.1.20` or shortened IPv6) with 1-click copy.
struct CopyableAddressPill: View {
  var title: LocalizedStringKey?
  let address: String
  var maxDisplayLength: Int = 22
  @State private var copied = false

  private var displayAddress: String {
    guard address.count > maxDisplayLength else { return address }
    let head = address.prefix(9)
    let tail = address.suffix(6)
    return "\(head)…\(tail)"
  }

  var body: some View {
    Button {
      copyToPasteboard(address)
      withAnimation(.easeInOut(duration: 0.15)) { copied = true }
      Task {
        try? await Task.sleep(for: .seconds(1.6))
        withAnimation(.easeInOut(duration: 0.15)) { copied = false }
      }
    } label: {
      HStack(spacing: 5) {
        if let title {
          Text(title)
            .foregroundStyle(.secondary)
        }
        Text(verbatim: displayAddress)
          .monospaced()
        Image(systemName: copied ? "checkmark" : "doc.on.doc")
          .font(.system(size: 10, weight: .semibold))
          .foregroundStyle(copied ? Color.green : Color.secondary)
      }
      .font(.caption)
      .fixedSize()
      .padding(.horizontal, 9)
      .padding(.vertical, 5)
      .background(.quaternary.opacity(0.65), in: .capsule)
    }
    .buttonStyle(.plain)
    .help(address)
  }
}

/// macOS grouped surface card matching native System Settings geometry.
struct SurfaceCard<Content: View>: View {
  var padding: CGFloat = 14
  var fillHeight: Bool = false
  @ViewBuilder var content: () -> Content

  var body: some View {
    VStack(alignment: .leading, spacing: 0) {
      content()
    }
    .padding(padding)
    .frame(maxWidth: .infinity, maxHeight: fillHeight ? .infinity : nil, alignment: .topLeading)
    .background(Color(nsColor: .controlBackgroundColor), in: .rect(cornerRadius: 14))
    .overlay(
      RoundedRectangle(cornerRadius: 14)
        .strokeBorder(Color(nsColor: .separatorColor).opacity(0.6), lineWidth: 0.5)
    )
  }
}

/// A plain button that tints its background under the pointer, for rows and cells that open or
/// select something.
struct HoverHighlightButtonStyle: ButtonStyle {
  var selected = false
  var cornerRadius: CGFloat = 0

  func makeBody(configuration: Configuration) -> some View {
    Highlight(configuration: configuration, selected: selected, cornerRadius: cornerRadius)
  }

  private struct Highlight: View {
    let configuration: Configuration
    let selected: Bool
    let cornerRadius: CGFloat
    @State private var hovered = false

    private var opacity: Double {
      if configuration.isPressed { return 0.12 }
      if selected { return 0.09 }
      return hovered ? 0.05 : 0
    }

    var body: some View {
      configuration.label
        .contentShape(.rect)
        .background(Color.primary.opacity(opacity), in: .rect(cornerRadius: cornerRadius))
        .onHover { hovered = $0 }
    }
  }
}

/// Primary heading for a workspace page.
struct PageHeading<Actions: View>: View {
  let title: LocalizedStringKey
  @ViewBuilder var actions: () -> Actions

  var body: some View {
    HStack(spacing: 12) {
      Text(title).font(.system(size: 22, weight: .semibold))
      Spacer(minLength: 8)
      actions()
    }
  }
}

/// Subtle inset metric tile used inside the Home active stream card and Desktop mode details.
struct MetricTile: View {
  let title: LocalizedStringKey
  let value: String

  var body: some View {
    VStack(alignment: .leading, spacing: 2) {
      Text(title)
        .font(.caption)
        .foregroundStyle(.secondary)
      Text(verbatim: value)
        .font(.callout.weight(.medium))
        .monospacedDigit()
        .lineLimit(1)
        .truncationMode(.middle)
        .help(value)
    }
    .padding(.horizontal, 10)
    .padding(.vertical, 7)
    .frame(maxWidth: .infinity, alignment: .leading)
    .background(.quaternary.opacity(0.42), in: .rect(cornerRadius: 8))
  }
}

/// Asks to stop the service, which ends streams and keeps devices out until it starts again.
struct StopServiceConfirmation: ViewModifier {
  @Binding var isPresented: Bool
  let model: AppModel

  func body(content: Content) -> some View {
    content.confirmationDialog("Stop the service?", isPresented: $isPresented) {
      Button("Stop Service", role: .destructive) {
        model.stopService()
      }
      Button("Cancel", role: .cancel) {}
    } message: {
      Text("iPads can't connect until you start it again. Streams in progress end.")
    }
  }
}

/// Shows what didn't work until the user dismisses it.
struct NoticeAlert: ViewModifier {
  let model: AppModel

  func body(content: Content) -> some View {
    content.alert(
      model.notice ?? "",
      isPresented: Binding(get: { model.notice != nil }, set: { if !$0 { model.dismissNotice() } })
    ) {
      Button("OK") {
        model.dismissNotice()
      }
    }
  }
}

/// The banner for a device waiting to pair, opening the native PIN pairing sheet directly.
struct PairingRequestBanner: View {
  let model: AppModel
  var opener: WindowOpener? = nil

  var body: some View {
    HStack(spacing: 12) {
      Image(systemName: "lock.ipad")
        .font(.title2)
        .foregroundStyle(.tint)
        .accessibilityHidden(true)
      VStack(alignment: .leading, spacing: 2) {
        Text("A device wants to pair")
          .fontWeight(.semibold)
        Text("Enter the PIN shown on the device.")
          .font(.callout)
          .foregroundStyle(.secondary)
      }
      Spacer(minLength: 8)
      Button("Enter PIN…") {
        model.openPairingFlow(using: opener)
      }
      .buttonStyle(.borderedProminent)
      .controlSize(.small)
    }
  }
}

/// The banner for Open at Login when launchd refuses to start this build, with the way to fix it.
struct LoginItemRefusedBanner: View {
  let loginItem: LoginItem

  var body: some View {
    HStack(spacing: 12) {
      Image(systemName: "exclamationmark.triangle")
        .font(.title2)
        .foregroundStyle(.orange)
        .accessibilityHidden(true)
      VStack(alignment: .leading, spacing: 2) {
        Text("macOS didn't start Open at Login")
          .fontWeight(.semibold)
        Text("It refused this build. Turning it on again lets launchd run it.")
          .font(.callout)
          .foregroundStyle(.secondary)
      }
      Spacer(minLength: 8)
      Button("Turn On Again") {
        loginItem.registerAgain()
      }
    }
  }
}

extension AppModel {
  /// Confirm from the invoking window, including commands invoked from the menu bar.
  func requestServiceRestart() {
    if !streams.isEmpty || isPausedSession || sessionStatus.activeSessions > 0 {
      let alert = NSAlert()
      alert.messageText = String(localized: "Restart and end all streams?")
      alert.informativeText = String(localized: "This disconnects all devices and ends paused sessions.")
      alert.alertStyle = .warning
      alert.addButton(withTitle: String(localized: "Cancel"))
      alert.addButton(withTitle: String(localized: "Restart Service")).hasDestructiveAction = true
      NSApplication.shared.activate()
      guard alert.runModal() == .alertSecondButtonReturn else { return }
    }
    if phase == .running { restartService() }
  }
}
