import AppKit
@preconcurrency import AVFoundation
import CoreAudio
import HostKit
import SwiftUI

/// Scene identifiers for independent, draggable Toolbox utility windows so users can move a test
/// onto an extended iPad display without blocking the main window's live telemetry.
public enum ToolboxWindowID {
  public static let latencyClock = "toolbox-latency-clock"
  public static let touchPad = "toolbox-touch-pad"
  public static let framePacing = "toolbox-frame-pacing"
}

/// Native macOS streaming test toolbox: End-to-end Latency Clock, Touch & Apple Pencil Pad,
/// Frame Pacing & A/V Sync test, and Virtual Microphone input monitor.
public struct ToolboxView: View {
  let model: AppModel
  @Environment(\.openWindow) private var openWindow
  @State private var micMonitor = MicrophoneLevelMonitor()

  public init(model: AppModel) {
    self.model = model
  }

  public var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 18) {
        VStack(alignment: .leading, spacing: 2) {
          Text("Test Toolbox")
            .font(.title3.weight(.semibold))
          Text("Opens independent test windows you can drag onto an extended display while keeping telemetry visible.")
            .font(.caption)
            .foregroundStyle(.secondary)
        }

        // Visual & Input Tests
        VStack(alignment: .leading, spacing: 8) {
          Text("Interactive Tests")
            .font(.subheadline.weight(.semibold))
            .foregroundStyle(.secondary)
            .padding(.horizontal, 2)

          SurfaceCard(padding: 0) {
            toolRow(
              symbol: "stopwatch",
              title: "Latency Test Clock",
              detail: String(localized: "High-precision millisecond clock and frame strip. Photograph Mac and iPad side by side to measure glass-to-glass latency."),
              buttonTitle: String(localized: "Open Clock")
            ) {
              openWindow(id: ToolboxWindowID.latencyClock)
            }
            Divider().padding(.leading, 14)
            toolRow(
              symbol: "pencil.tip.crop.circle",
              title: "Touch & Apple Pencil Pad",
              detail: String(localized: "Live drawing surface that displays pointer coordinates, pressure, and tilt to verify native touch and pen delivery."),
              buttonTitle: String(localized: "Open Pad")
            ) {
              openWindow(id: ToolboxWindowID.touchPad)
            }
            Divider().padding(.leading, 14)
            toolRow(
              symbol: "waveform.path.ecg",
              title: "Frame Pacing & A/V Sync",
              detail: String(localized: "Smooth motion bar and 1 Hz audio-visual flash to spot micro-stutter or audio drift."),
              buttonTitle: String(localized: "Open Test")
            ) {
              openWindow(id: ToolboxWindowID.framePacing)
            }
          }
        }

        // Virtual Microphone Input Monitor
        VStack(alignment: .leading, spacing: 8) {
          Text("Microphone Loopback Monitor")
            .font(.subheadline.weight(.semibold))
            .foregroundStyle(.secondary)
            .padding(.horizontal, 2)

          SurfaceCard(padding: 14) {
            VStack(alignment: .leading, spacing: 10) {
              HStack(spacing: 12) {
                Image(systemName: "mic.fill")
                  .font(.system(size: 14, weight: .medium))
                  .foregroundStyle(micMonitor.running ? Color.white : Color.secondary)
                  .frame(width: 30, height: 30)
                  .background(micMonitor.running ? AnyShapeStyle(Color.accentColor) : AnyShapeStyle(.quaternary), in: .circle)
                VStack(alignment: .leading, spacing: 2) {
                  Text("Default Input Level")
                    .font(.callout.weight(.medium))
                  Text(verbatim: micMonitor.deviceName.isEmpty
                       ? String(localized: "Select iPad Microphone (Sunshine Enhanced) in macOS Sound Input, then speak on your iPad.")
                       : micMonitor.deviceName)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                }
                Spacer(minLength: 8)
                Button(micMonitor.running ? String(localized: "Stop") : String(localized: "Start Monitor")) {
                  if micMonitor.running {
                    micMonitor.stop()
                  } else {
                    micMonitor.start()
                  }
                }
                .controlSize(.small)
              }

              GeometryReader { geo in
                ZStack(alignment: .leading) {
                  RoundedRectangle(cornerRadius: 4)
                    .fill(.quaternary.opacity(0.6))
                  RoundedRectangle(cornerRadius: 4)
                    .fill(micMonitor.level > 0.85 ? Color.orange : Color.green)
                    .frame(width: max(0, geo.size.width * CGFloat(micMonitor.level)))
                    .animation(.linear(duration: 0.06), value: micMonitor.level)
                }
              }
              .frame(height: 8)

              if let error = micMonitor.errorMessage {
                Text(verbatim: error)
                  .font(.caption)
                  .foregroundStyle(.orange)
              }
            }
          }
        }
      }
      .padding(.horizontal, 24)
      .padding(.vertical, 18)
    }
    .onDisappear {
      micMonitor.stop()
    }
  }

  private func toolRow(symbol: String, title: LocalizedStringKey, detail: String,
                       buttonTitle: String, action: @escaping () -> Void) -> some View {
    HStack(spacing: 12) {
      Image(systemName: symbol)
        .font(.system(size: 14, weight: .medium))
        .foregroundStyle(Color.accentColor)
        .frame(width: 30, height: 30)
        .background(Color.accentColor.opacity(0.14), in: .rect(cornerRadius: 8))
        .accessibilityHidden(true)
      VStack(alignment: .leading, spacing: 2) {
        Text(title).font(.callout.weight(.medium))
        Text(verbatim: detail)
          .font(.caption)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
      }
      Spacer(minLength: 10)
      Button(buttonTitle, action: action)
        .controlSize(.small)
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 11)
  }
}

/// High-precision millisecond clock + color phase strip for glass-to-glass latency photography.
/// Presented in its own non-modal window so it can float or sit on an extended display.
public struct LatencyClockWindow: View {
  @State private var alwaysOnTop = false

  private static let formatter: DateFormatter = {
    let f = DateFormatter()
    f.dateFormat = "HH:mm:ss.SSS"
    return f
  }()

  public init() {}

  public var body: some View {
    VStack(spacing: 16) {
      HStack {
        Text("Latency Test Clock")
          .font(.headline)
        Spacer()
        Toggle("Always on Top", isOn: $alwaysOnTop)
          .toggleStyle(.checkbox)
          .controlSize(.small)
      }

      TimelineView(.animation) { context in
        let date = context.date
        let ms = Int((date.timeIntervalSince1970 * 1000).rounded(.down))
        let slot = (ms / 16) % 10

        VStack(spacing: 18) {
          Text(verbatim: Self.formatter.string(from: date))
            .font(.system(size: 64, weight: .bold, design: .monospaced))
            .monospacedDigit()
            .minimumScaleFactor(0.5)
            .lineLimit(1)
            .padding(.top, 8)

          HStack(spacing: 6) {
            ForEach(0..<10, id: \.self) { idx in
              RoundedRectangle(cornerRadius: 6)
                .fill(idx == slot ? Color.accentColor : Color.secondary.opacity(0.18))
                .frame(height: 36)
                .overlay {
                  Text(verbatim: "\(idx)")
                    .font(.caption.weight(.semibold))
                    .foregroundStyle(idx == slot ? Color.white : Color.secondary)
                }
            }
          }

          Text("Photograph your Mac and iPad screens together. Subtract the two timestamps to get total glass-to-glass latency.")
            .font(.callout)
            .foregroundStyle(.secondary)
            .multilineTextAlignment(.center)
            .frame(maxWidth: 460)
        }
        .padding(20)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(.quaternary.opacity(0.32), in: .rect(cornerRadius: 12))
      }
    }
    .padding(20)
    .frame(minWidth: 500, minHeight: 260)
    .background(WindowLevelBridge(floating: alwaysOnTop))
  }
}

/// Interactive pressure & tilt test surface backed by native AppKit NSEvent tablet/pointer capture.
/// Presented in its own resizable window so it can be dragged onto an iPad's extended display.
public struct TouchPencilTestWindow: View {
  @State private var clearToken = 0
  @State private var telemetry = PointerTelemetry()
  @State private var alwaysOnTop = false

  public init() {}

  public var body: some View {
    VStack(alignment: .leading, spacing: 14) {
      HStack {
        VStack(alignment: .leading, spacing: 2) {
          Text("Touch & Apple Pencil Pad")
            .font(.headline)
          Text("Draw with Apple Pencil, touch, or mouse to inspect live pressure and tilt telemetry.")
            .font(.caption)
            .foregroundStyle(.secondary)
        }
        Spacer()
        Toggle("Always on Top", isOn: $alwaysOnTop)
          .toggleStyle(.checkbox)
          .controlSize(.small)
        Button("Clear") {
          clearToken += 1
          telemetry = PointerTelemetry()
        }
      }

      HStack(spacing: 10) {
        MetricTile(title: "Position", value: String(format: "%.0f, %.0f", telemetry.x, telemetry.y))
        MetricTile(title: "Pressure", value: "\(Int((telemetry.pressure * 100).rounded()))%")
        MetricTile(title: "Tilt", value: String(format: "%.2f, %.2f", telemetry.tiltX, telemetry.tiltY))
        MetricTile(title: "Strokes", value: "\(telemetry.strokes)")
      }

      PressureDrawingRepresentable(clearToken: clearToken, telemetry: $telemetry)
        .frame(minHeight: 260, maxHeight: .infinity)
        .background(Color(nsColor: .textBackgroundColor), in: .rect(cornerRadius: 10))
        .overlay(
          RoundedRectangle(cornerRadius: 10)
            .strokeBorder(Color(nsColor: .separatorColor).opacity(0.6), lineWidth: 0.75)
        )
        .clipShape(.rect(cornerRadius: 10))
    }
    .padding(20)
    .frame(minWidth: 520, minHeight: 400)
    .background(WindowLevelBridge(floating: alwaysOnTop))
  }
}

struct PointerTelemetry: Equatable {
  var x: CGFloat = 0
  var y: CGFloat = 0
  var pressure: Float = 0
  var tiltX: CGFloat = 0
  var tiltY: CGFloat = 0
  var strokes: Int = 0

  /// Safely extracts pressure and tilt from an `NSEvent` without triggering AppKit's
  /// `NSInternalInconsistencyException` on non-tablet mouse events.
  static func from(event: NSEvent, at point: NSPoint, strokes: Int) -> PointerTelemetry {
    let supportsPressure: Bool = switch event.type {
    case .leftMouseDown, .leftMouseDragged, .leftMouseUp,
         .rightMouseDown, .rightMouseDragged, .rightMouseUp,
         .otherMouseDown, .otherMouseDragged, .otherMouseUp,
         .tabletPoint, .pressure:
      true
    default:
      false
    }
    let pressure = supportsPressure ? event.pressure : 0
    let hasTilt = event.type == .tabletPoint || (supportsPressure && event.subtype == .tabletPoint)
    let tilt = hasTilt ? event.tilt : .zero
    return PointerTelemetry(
      x: point.x,
      y: point.y,
      pressure: pressure,
      tiltX: tilt.x,
      tiltY: tilt.y,
      strokes: strokes
    )
  }
}

private struct PressureDrawingRepresentable: NSViewRepresentable {
  let clearToken: Int
  @Binding var telemetry: PointerTelemetry

  func makeNSView(context: Context) -> PressureCanvasView {
    let view = PressureCanvasView()
    view.onUpdate = { next in
      telemetry = next
    }
    return view
  }

  func updateNSView(_ nsView: PressureCanvasView, context: Context) {
    if nsView.lastClearToken != clearToken {
      nsView.lastClearToken = clearToken
      nsView.clearStrokes()
    }
  }
}

final class PressureCanvasView: NSView {
  struct Segment {
    let from: NSPoint
    let to: NSPoint
    let width: CGFloat
  }

  var lastClearToken = 0
  var onUpdate: ((PointerTelemetry) -> Void)?

  private var segments: [Segment] = []
  private var lastPoint: NSPoint?
  private var activeTouches: [AnyHashable: NSPoint] = [:]
  private var strokeCount = 0

  override var isFlipped: Bool { true }

  override init(frame frameRect: NSRect) {
    super.init(frame: frameRect)
    allowedTouchTypes = [.direct, .indirect]
    wantsRestingTouches = false
  }

  @available(*, unavailable)
  required init?(coder: NSCoder) {
    fatalError("init(coder:) has not been implemented")
  }

  func clearStrokes() {
    segments.removeAll()
    lastPoint = nil
    activeTouches.removeAll()
    strokeCount = 0
    needsDisplay = true
  }

  override func mouseDown(with event: NSEvent) {
    let pt = convert(event.locationInWindow, from: nil)
    lastPoint = pt
    strokeCount += 1
    report(event: event, at: pt)
  }

  override func mouseDragged(with event: NSEvent) {
    let pt = convert(event.locationInWindow, from: nil)
    let sample = PointerTelemetry.from(event: event, at: pt, strokes: strokeCount)
    let pressure = max(sample.pressure, 0.15)
    if let prev = lastPoint {
      segments.append(Segment(from: prev, to: pt, width: CGFloat(1.5 + pressure * 8.5)))
      needsDisplay = true
    }
    lastPoint = pt
    onUpdate?(sample)
  }

  override func mouseUp(with event: NSEvent) {
    let pt = convert(event.locationInWindow, from: nil)
    lastPoint = nil
    report(event: event, at: pt)
  }

  override func tabletPoint(with event: NSEvent) {
    let pt = convert(event.locationInWindow, from: nil)
    let sample = PointerTelemetry.from(event: event, at: pt, strokes: strokeCount)
    if sample.pressure > 0 {
      if let prev = lastPoint {
        segments.append(Segment(from: prev, to: pt, width: CGFloat(1.5 + max(sample.pressure, 0.15) * 8.5)))
        needsDisplay = true
      } else {
        strokeCount += 1
      }
      lastPoint = pt
    } else {
      lastPoint = nil
    }
    onUpdate?(PointerTelemetry(
      x: sample.x,
      y: sample.y,
      pressure: sample.pressure,
      tiltX: sample.tiltX,
      tiltY: sample.tiltY,
      strokes: strokeCount
    ))
  }

  private func touchKey(_ touch: NSTouch) -> AnyHashable {
    if let object = touch.identity as? NSObject {
      return AnyHashable(object)
    }
    return AnyHashable(ObjectIdentifier(touch.identity))
  }

  override func touchesBegan(with event: NSEvent) {
    for touch in event.touches(matching: .began, in: self) {
      let norm = touch.normalizedPosition
      let pt = NSPoint(x: norm.x * bounds.width, y: (1 - norm.y) * bounds.height)
      activeTouches[touchKey(touch)] = pt
      strokeCount += 1
      onUpdate?(PointerTelemetry(x: pt.x, y: pt.y, pressure: 0.5, tiltX: 0, tiltY: 0, strokes: strokeCount))
    }
  }

  override func touchesMoved(with event: NSEvent) {
    for touch in event.touches(matching: .moved, in: self) {
      let norm = touch.normalizedPosition
      let pt = NSPoint(x: norm.x * bounds.width, y: (1 - norm.y) * bounds.height)
      let key = touchKey(touch)
      if let prev = activeTouches[key] {
        segments.append(Segment(from: prev, to: pt, width: 3.0))
        needsDisplay = true
      }
      activeTouches[key] = pt
      onUpdate?(PointerTelemetry(x: pt.x, y: pt.y, pressure: 0.5, tiltX: 0, tiltY: 0, strokes: strokeCount))
    }
  }

  override func touchesEnded(with event: NSEvent) {
    for touch in event.touches(matching: .ended, in: self) {
      activeTouches.removeValue(forKey: touchKey(touch))
    }
  }

  override func touchesCancelled(with event: NSEvent) {
    for touch in event.touches(matching: .cancelled, in: self) {
      activeTouches.removeValue(forKey: touchKey(touch))
    }
  }

  private func report(event: NSEvent, at point: NSPoint) {
    onUpdate?(PointerTelemetry.from(event: event, at: point, strokes: strokeCount))
  }

  override func draw(_ dirtyRect: NSRect) {
    super.draw(dirtyRect)
    NSColor.controlAccentColor.setStroke()
    for seg in segments {
      let path = NSBezierPath()
      path.lineWidth = seg.width
      path.lineCapStyle = .round
      path.move(to: seg.from)
      path.line(to: seg.to)
      path.stroke()
    }
  }
}

/// Smooth motion sweep + 1 Hz A/V sync tick to verify pacing and lip sync.
/// Presented in its own resizable non-modal window for cross-display testing.
public struct FramePacingTestWindow: View {
  @State private var audioTickEnabled = true
  @State private var alwaysOnTop = false
  @State private var lastBeepSecond = -1

  public init() {}

  public var body: some View {
    VStack(spacing: 16) {
      HStack {
        Text("Frame Pacing & A/V Sync")
          .font(.headline)
        Spacer()
        Toggle("1 Hz Audio Tick", isOn: $audioTickEnabled)
          .toggleStyle(.checkbox)
          .controlSize(.small)
        Toggle("Always on Top", isOn: $alwaysOnTop)
          .toggleStyle(.checkbox)
          .controlSize(.small)
      }

      TimelineView(.animation) { context in
        let t = context.date.timeIntervalSince1970
        let frac = t - floor(t)
        let wholeSec = Int(floor(t))
        let flash = frac < 0.08
        let pos = abs((t.truncatingRemainder(dividingBy: 2.0)) - 1.0)

        VStack(spacing: 14) {
          GeometryReader { geo in
            let barWidth: CGFloat = 18
            ZStack(alignment: .leading) {
              RoundedRectangle(cornerRadius: 10)
                .fill(.quaternary.opacity(0.35))
              // Center flash indicator
              Rectangle()
                .fill(flash ? Color.green : Color.secondary.opacity(0.25))
                .frame(width: 4)
                .position(x: geo.size.width / 2, y: geo.size.height / 2)
              // Sweeping vertical motion bar
              RoundedRectangle(cornerRadius: 4)
                .fill(Color.accentColor)
                .frame(width: barWidth, height: max(20, geo.size.height - 20))
                .offset(x: CGFloat(pos) * max(0, geo.size.width - barWidth - 16) + 8)
            }
          }
          .frame(minHeight: 130, maxHeight: .infinity)

          HStack(spacing: 12) {
            Circle()
              .fill(flash ? Color.green : Color.secondary.opacity(0.25))
              .frame(width: 14, height: 14)
            Text("The green center flash coincides with each 1-second audio tick. Watch for smooth bar motion without judder.")
              .font(.caption)
              .foregroundStyle(.secondary)
            Spacer(minLength: 0)
          }
        }
        .onChange(of: wholeSec) { _, nextSec in
          if audioTickEnabled, nextSec != lastBeepSecond {
            lastBeepSecond = nextSec
            NSSound(named: NSSound.Name("Tink"))?.play()
          }
        }
      }
    }
    .padding(20)
    .frame(minWidth: 500, minHeight: 250)
    .background(WindowLevelBridge(floating: alwaysOnTop))
  }
}

/// Keeps an auxiliary Toolbox test window floating above other windows when requested.
private struct WindowLevelBridge: NSViewRepresentable {
  let floating: Bool

  func makeNSView(context: Context) -> NSView {
    let view = NSView(frame: .zero)
    DispatchQueue.main.async { [weak view] in
      view?.window?.level = floating ? .floating : .normal
    }
    return view
  }

  func updateNSView(_ nsView: NSView, context: Context) {
    nsView.window?.level = floating ? .floating : .normal
  }
}

/// Real-time CoreAudio / AVAudioEngine microphone input level monitor.
@MainActor
@Observable
final class MicrophoneLevelMonitor {
  private(set) var running = false
  private(set) var level: Float = 0
  private(set) var deviceName: String = ""
  private(set) var errorMessage: String?

  @ObservationIgnored private var engine: AVAudioEngine?

  func start() {
    guard !running else { return }
    errorMessage = nil
    deviceName = Self.defaultInputDeviceName()
    let audioEngine = AVAudioEngine()
    let input = audioEngine.inputNode
    let format = input.outputFormat(forBus: 0)
    guard format.sampleRate > 0, format.channelCount > 0 else {
      errorMessage = String(localized: "No active audio input device was found.")
      return
    }
    input.installTap(onBus: 0, bufferSize: 1024, format: format) { [weak self] buffer, _ in
      guard let data = buffer.floatChannelData?[0] else { return }
      let frameCount = Int(buffer.frameLength)
      guard frameCount > 0 else { return }
      var sum: Float = 0
      for i in 0..<frameCount {
        let sample = data[i]
        sum += sample * sample
      }
      let rms = sqrt(sum / Float(frameCount))
      let normalized = min(1, max(0, (20 * log10(max(rms, 0.00001)) + 55) / 55))
      Task { @MainActor [weak self] in
        self?.level = normalized
      }
    }
    do {
      try audioEngine.start()
      engine = audioEngine
      running = true
    } catch {
      input.removeTap(onBus: 0)
      errorMessage = String(localized: "Couldn't start audio input monitoring. Check Microphone permission.")
    }
  }

  func stop() {
    if let engine {
      engine.inputNode.removeTap(onBus: 0)
      engine.stop()
      self.engine = nil
    }
    running = false
    level = 0
  }

  private static func defaultInputDeviceName() -> String {
    var deviceID = AudioDeviceID(0)
    var size = UInt32(MemoryLayout<AudioDeviceID>.size)
    var addr = AudioObjectPropertyAddress(
      mSelector: kAudioHardwarePropertyDefaultInputDevice,
      mScope: kAudioObjectPropertyScopeGlobal,
      mElement: kAudioObjectPropertyElementMain
    )
    guard AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &addr, 0, nil, &size, &deviceID) == noErr,
          deviceID != 0 else { return "" }
    var name: Unmanaged<CFString>?
    var nameSize = UInt32(MemoryLayout<Unmanaged<CFString>?>.size)
    var nameAddr = AudioObjectPropertyAddress(
      mSelector: kAudioObjectPropertyName,
      mScope: kAudioObjectPropertyScopeGlobal,
      mElement: kAudioObjectPropertyElementMain
    )
    guard withUnsafeMutablePointer(to: &name, { ptr in
      AudioObjectGetPropertyData(deviceID, &nameAddr, 0, nil, &nameSize, ptr)
    }) == noErr, let cfName = name?.takeRetainedValue() else { return "" }
    return cfName as String
  }
}
