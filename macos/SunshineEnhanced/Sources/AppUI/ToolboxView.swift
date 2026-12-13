import HostKit
import SwiftUI

/// Tests for what numbers can't show: the delay between both screens, touch and Apple Pencil,
/// smoothness, sound in step with the picture, and the device's microphone.
public struct ToolboxView: View {
  let model: AppModel
  private let windows: TestWindows
  @Environment(\.openSettings) private var openSettings
  @State private var microphone = MicrophoneMonitor()

  public init(model: AppModel) {
    self.init(model: model, windows: model.testWindows)
  }

  init(model: AppModel, windows: TestWindows) {
    self.model = model
    self.windows = windows
  }

  /// The streaming device, when only one streams.
  private var deviceName: String? {
    guard model.streams.count == 1, let stream = model.streams.first else { return nil }
    return model.deviceName(of: stream)
  }

  private var deviceScreen: TestScreen? { windows.screens.first(where: \.isDevice) }

  /// Where the tests open.
  private var context: String {
    let device = deviceName ?? "iPad"
    if deviceScreen != nil {
      return String(localized: "Tests open right on \(device).")
    }
    return model.streams.isEmpty
      ? String(localized: "Tests open on this Mac. While a device streams, they open on its screen.")
      : String(localized: "\(device) shows this Mac's screen, so tests open here.")
  }

  /// Why the clock has nothing to compare with.
  private var clockNote: String? {
    if deviceScreen == nil {
      return model.streams.isEmpty ? String(localized: "Needs a streaming device to compare with.") : nil
    }
    return windows.screens.contains { !$0.isDevice } ? nil
      : String(localized: "Needs both screens on. Use Extend instead of Replace Main.")
  }

  private var check: MicrophoneCheck {
    MicrophoneCheck(enabled: model.config?.streamMicrophone,
                    driverInstalled: model.audioDrivers.virtualMicrophoneInstalled,
                    device: model.streams.isEmpty ? nil : deviceName ?? "iPad",
                    inputPresent: microphone.inputPresent, phase: microphone.phase, heard: microphone.heard)
  }

  private func places(_ tool: TestTool) -> String {
    TestWindows.places(for: tool, among: windows.screens)
      .map { $0.isDevice ? deviceName ?? "iPad" : $0.name }
      .joined(separator: " + ")
  }

  public var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 18) {
        VStack(alignment: .leading, spacing: 2) {
          Text("Test Toolbox")
            .font(.title3.weight(.semibold))
          Text(verbatim: context)
            .font(.caption)
            .foregroundStyle(.secondary)
        }

        HStack(alignment: .top, spacing: 14) {
          card(.latencyClock, detail: String(localized: "The same clock on both screens. Take one photo of them: the difference is the delay."),
               note: clockNote) { ClockPreview(running: $0) }
          card(.touchPad, detail: String(localized: "Draw to see whether position, pressure and tilt arrive correctly.")) { _ in
            PadPreview()
          }
          card(.framePacing, detail: String(localized: "The bar should glide evenly, and flash and tick come together.")) {
            PacingPreview(running: $0)
          }
        }
        .fixedSize(horizontal: false, vertical: true)

        MicrophoneCard(
          check: check, level: microphone.level, peak: microphone.peak,
          start: { Task { await microphone.start() } },
          stop: { microphone.stop() },
          turnOn: { Task { await model.setStreamMicrophone(true) } },
          openAudioSettings: {
            model.selectedSettingsTab = .audio
            openSettings()
          }
        )
      }
      .padding(.horizontal, 24)
      .padding(.vertical, 18)
      .frame(maxWidth: 1080)
      .frame(maxWidth: .infinity)
    }
    .onAppear { windows.refreshScreens() }
    .task {
      while !Task.isCancelled {
        microphone.refresh()
        try? await Task.sleep(for: .seconds(1))
      }
    }
    .onDisappear { microphone.stop() }
  }

  private func card(_ tool: TestTool, detail: String, note: String? = nil,
                    @ViewBuilder preview: @escaping (_ running: Bool) -> some View) -> some View {
    TestCard(title: tool.title, detail: detail, places: places(tool), note: note, isOpen: windows.isOpen(tool),
             preview: preview) {
      if windows.isOpen(tool) {
        windows.close(tool)
      } else {
        windows.open(tool, deviceName: deviceName)
      }
    }
  }
}

/// One test: what it looks like, what to look for, and where it opens.
private struct TestCard<Preview: View>: View {
  let title: String
  let detail: String
  let places: String
  let note: String?
  let isOpen: Bool
  @ViewBuilder let preview: (_ running: Bool) -> Preview
  let toggle: () -> Void
  @State private var hovered = false
  @Environment(\.accessibilityReduceMotion) private var reduceMotion

  var body: some View {
    SurfaceCard(padding: 0, fillHeight: true) {
      // Moves only under the pointer: a page that always does would keep a stream busy.
      preview(hovered && !reduceMotion)
        .frame(maxWidth: .infinity)
        .frame(height: 148)
        .background { Rectangle().fill(Color.accentColor.opacity(0.06)) }
        .accessibilityHidden(true)
      Divider()
      VStack(alignment: .leading, spacing: 4) {
        Text(verbatim: title)
          .font(.callout.weight(.semibold))
        Text(verbatim: detail)
          .font(.caption)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
        Spacer(minLength: 10)
        HStack(spacing: 8) {
          status
          Spacer(minLength: 0)
          Button(isOpen ? String(localized: "Close") : String(localized: "Open"), action: toggle)
            .controlSize(.small)
            .fixedSize()
        }
      }
      .padding(14)
      .frame(maxHeight: .infinity, alignment: .top)
    }
    .clipShape(.rect(cornerRadius: 14))
    .onHover { hovered = $0 }
  }

  @ViewBuilder private var status: some View {
    if let note, !isOpen {
      Text(verbatim: note)
        .font(.caption)
        .foregroundStyle(.orange)
        .fixedSize(horizontal: false, vertical: true)
    } else {
      HStack(spacing: 5) {
        Image(systemName: isOpen ? "circle.fill" : "display")
          .font(.system(size: isOpen ? 7 : 10))
          .foregroundStyle(isOpen ? AnyShapeStyle(.green) : AnyShapeStyle(.secondary))
        Text(verbatim: places)
          .lineLimit(1)
          .truncationMode(.middle)
      }
      .font(.caption)
      .foregroundStyle(.secondary)
      .help(places)
    }
  }
}

/// A small screen for the previews.
private struct PreviewScreen<Content: View>: View {
  let size: CGSize
  @ViewBuilder let content: () -> Content

  var body: some View {
    content()
      .frame(width: size.width, height: size.height)
      .background(Color(nsColor: .textBackgroundColor), in: .rect(cornerRadius: 7))
      .clipShape(.rect(cornerRadius: 7))
      .overlay(RoundedRectangle(cornerRadius: 7).strokeBorder(Color.secondary.opacity(0.45), lineWidth: 1.5))
  }
}

/// Two screens with the same clock, the second a little behind.
private struct ClockPreview: View {
  let running: Bool

  var body: some View {
    TimelineView(.animation(paused: !running)) { context in
      let seconds = running ? context.date.timeIntervalSince1970.truncatingRemainder(dividingBy: 60) : 30.12
      HStack(alignment: .bottom, spacing: 10) {
        screen(CGSize(width: 108, height: 68), seconds: seconds)
        screen(CGSize(width: 84, height: 60), seconds: seconds - 0.064)
      }
      .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
  }

  private func screen(_ size: CGSize, seconds: Double) -> some View {
    let seconds = max(0, seconds)
    let slot = Int(seconds * 1000 / 16) % 5
    return PreviewScreen(size: size) {
      VStack(spacing: 7) {
        Text(verbatim: String(format: "%06.3f", seconds))
          .font(.system(size: size.width * 0.17, weight: .bold, design: .monospaced))
        HStack(spacing: 3) {
          ForEach(0..<5, id: \.self) { index in
            RoundedRectangle(cornerRadius: 2)
              .fill(index == slot ? Color.accentColor : Color.secondary.opacity(0.22))
              .frame(width: size.width * 0.12, height: 7)
          }
        }
      }
    }
  }
}

/// A stroke that swells with pressure.
private struct PadPreview: View {
  var body: some View {
    PreviewScreen(size: CGSize(width: 124, height: 88)) {
      Canvas { context, size in
        let steps = 60
        func point(_ t: Double) -> CGPoint {
          CGPoint(x: size.width * (0.12 + 0.7 * t), y: size.height * (0.56 - 0.26 * sin(t * 2 * .pi)))
        }
        for step in 0..<steps {
          let t = Double(step) / Double(steps)
          var path = Path()
          path.move(to: point(t))
          path.addLine(to: point(t + 1 / Double(steps)))
          context.stroke(path, with: .color(.accentColor),
                         style: StrokeStyle(lineWidth: 1.5 + 6 * sin(t * .pi), lineCap: .round))
        }
      }
    }
    .overlay(alignment: .topLeading) {
      Image(systemName: "pencil")
        .font(.system(size: 24))
        .foregroundStyle(.secondary)
        // Its tip is where the stroke ends.
        .offset(x: 124 * 0.82 - 1, y: 88 * 0.56 - 23)
    }
    .frame(maxWidth: .infinity, maxHeight: .infinity)
  }
}

/// A bar gliding from side to side, and a flash once a second.
private struct PacingPreview: View {
  let running: Bool

  var body: some View {
    TimelineView(.animation(paused: !running)) { context in
      let time = running ? context.date.timeIntervalSince1970.truncatingRemainder(dividingBy: 2) : 0.54
      let place = abs(time - 1)
      let flash = !running || time.truncatingRemainder(dividingBy: 1) < 0.12
      let size = CGSize(width: 156, height: 88)
      PreviewScreen(size: size) {
        ZStack(alignment: .leading) {
          Rectangle()
            .fill(flash ? Color.green : Color.secondary.opacity(0.25))
            .frame(width: 3)
            .offset(x: size.width / 2 - 1.5)
          ForEach(0..<4, id: \.self) { index in
            RoundedRectangle(cornerRadius: 3)
              .fill(Color.accentColor.opacity([1, 0.35, 0.2, 0.1][index]))
              .frame(width: 9, height: size.height - 24)
              .offset(x: 10 + (size.width - 29) * min(1, max(0, place + (time < 1 ? 1 : -1) * Double(index) * 0.075)))
          }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .leading)
      }
      .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
  }
}
