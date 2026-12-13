@preconcurrency import AVFoundation
import CoreAudio
import HostKit
import SwiftUI

/// What the microphone test can say now, and so what to do next.
enum MicrophoneCheck: Equatable {
  /// Devices' microphones are turned off in the settings.
  case off(streaming: Bool)
  case driverMissing
  case noStream
  /// A device streams but sent no sound yet. The service only adds the Mac's input once it does.
  case silent(device: String)
  case ready(device: String)
  case listening(device: String, heard: Bool)
  case denied
  case failed

  /// - Parameters:
  ///   - enabled: The service's setting, or nil while it isn't known.
  ///   - device: The streaming device's name, or nil when none streams.
  ///   - inputPresent: Whether the Mac has the devices' microphone as an input now.
  init(enabled: Bool?, driverInstalled: Bool, device: String?, inputPresent: Bool,
       phase: MicrophoneMonitor.Phase, heard: Bool) {
    if inputPresent {
      let name = device ?? "iPad"
      switch phase {
      case .idle: self = .ready(device: name)
      case .listening: self = .listening(device: name, heard: heard)
      case .denied: self = .denied
      case .failed: self = .failed
      }
      return
    }
    switch (enabled, device) {
    case (false?, _): self = .off(streaming: device != nil)
    case (true?, _) where !driverInstalled: self = .driverMissing
    case (_, let device?): self = .silent(device: device)
    default: self = .noStream
    }
  }

  var message: String {
    switch self {
    case .off(streaming: false): String(localized: "Off, so this Mac doesn't get the sound of devices.")
    case .off(streaming: true): String(localized: "Off for this stream. Turned on, it works from the next one.")
    case .driverMissing: String(localized: "Audio drivers not installed")
    case .noStream: String(localized: "Connect a device and turn on its microphone to test it.")
    case .silent(let device): String(localized: "Nothing from \(device) yet. Turn on its microphone, then say something.")
    case .ready(let device): String(localized: "\(device) is sending sound. Check that this Mac hears it.")
    case .listening(let device, heard: false): String(localized: "Say something to \(device).")
    case .listening(let device, heard: true): String(localized: "This Mac hears \(device).")
    case .denied: String(localized: "Sunshine Enhanced isn't allowed to use the microphone.")
    case .failed: String(localized: "Couldn't start audio input monitoring. Check Microphone permission.")
    }
  }

  var isProblem: Bool {
    switch self {
    case .driverMissing, .denied, .failed: true
    default: false
    }
  }

  var isListening: Bool {
    if case .listening = self { return true }
    return false
  }
}

/// The level of the devices' microphone as this Mac hears it.
@MainActor
@Observable
final class MicrophoneMonitor {
  enum Phase: Equatable {
    case idle, listening, denied, failed
  }

  /// The virtual microphone (`VIRTUAL_MICROPHONE_DEVICE_UID` in src/platform/macos/virtual_microphone.cpp).
  static let deviceUID = "SunshineEnhancedMicrophone_UID"
  /// Speech passes this; a quiet room doesn't.
  static let heardLevel: Float = 0.35

  private(set) var phase = Phase.idle
  private(set) var inputPresent = false
  private(set) var level: Float = 0
  /// The loudest lately.
  private(set) var peak: Float = 0
  private(set) var heard = false

  @ObservationIgnored private var engine: AVAudioEngine?
  @ObservationIgnored private var starting = false

  /// See whether the input is there; it comes with a device's first sound and goes with its stream.
  func refresh() {
    let present = Self.inputDevice() != nil
    if present != inputPresent { inputPresent = present }
    if !present, phase != .idle { stop() }
    if phase == .denied, AVCaptureDevice.authorizationStatus(for: .audio) == .authorized { phase = .idle }
  }

  func start() async {
    guard phase != .listening, !starting else { return }
    starting = true
    defer { starting = false }
    guard await AVCaptureDevice.requestAccess(for: .audio) else {
      phase = .denied
      return
    }
    guard let device = Self.inputDevice() else {
      refresh()
      return
    }
    let engine = AVAudioEngine()
    let input = engine.inputNode
    do {
      // The device itself rather than the Mac's input, which may have been changed since.
      try input.auAudioUnit.setDeviceID(device)
      let format = input.outputFormat(forBus: 0)
      guard format.sampleRate > 0, format.channelCount > 0 else {
        phase = .failed
        return
      }
      input.installTap(onBus: 0, bufferSize: 1024, format: format, block: Self.tap { [weak self] level in
        Task { @MainActor in self?.hear(level) }
      })
      try engine.start()
    } catch {
      input.removeTap(onBus: 0)
      phase = .failed
      return
    }
    self.engine = engine
    (level, peak, heard) = (0, 0, false)
    phase = .listening
  }

  func stop() {
    if let engine {
      engine.inputNode.removeTap(onBus: 0)
      engine.stop()
      self.engine = nil
    }
    phase = .idle
    (level, peak, heard) = (0, 0, false)
  }

  private func hear(_ next: Float) {
    guard phase == .listening else { return }
    level = next
    peak = max(next, peak - 0.008)
    if next >= Self.heardLevel { heard = true }
  }

  /// Made outside the main actor: Core Audio calls it on a thread of its own.
  nonisolated static func tap(_ report: @escaping @Sendable (Float) -> Void) -> AVAudioNodeTapBlock {
    { buffer, _ in report(level(of: buffer)) }
  }

  /// The loudness of a buffer, from 0 at -55 dB to 1 at full scale.
  nonisolated static func level(of buffer: AVAudioPCMBuffer) -> Float {
    let count = Int(buffer.frameLength)
    guard count > 0, let samples = buffer.floatChannelData?[0] else { return 0 }
    var sum: Float = 0
    for index in 0..<count {
      sum += samples[index] * samples[index]
    }
    let decibels = 10 * log10(max(sum / Float(count), 1e-10))
    return min(1, max(0, (decibels + 55) / 55))
  }

  private static func inputDevice() -> AudioDeviceID? {
    var address = AudioObjectPropertyAddress(mSelector: kAudioHardwarePropertyTranslateUIDToDevice,
                                             mScope: kAudioObjectPropertyScopeGlobal,
                                             mElement: kAudioObjectPropertyElementMain)
    var uid = deviceUID as CFString
    var device = AudioDeviceID(kAudioObjectUnknown)
    var size = UInt32(MemoryLayout<AudioDeviceID>.size)
    let status = withUnsafeMutablePointer(to: &uid) {
      AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &address,
                                 UInt32(MemoryLayout<CFString>.size), $0, &size, &device)
    }
    return status == noErr && device != kAudioObjectUnknown ? device : nil
  }
}

/// The microphone test: where the sound is on its way to this Mac, and its level once it arrives.
struct MicrophoneCard: View {
  let check: MicrophoneCheck
  var level: Float = 0
  var peak: Float = 0
  var start: () -> Void = {}
  var stop: () -> Void = {}
  var turnOn: () -> Void = {}
  var openAudioSettings: () -> Void = {}

  private var heard: Bool {
    if case .listening(_, heard: true) = check { return true }
    return false
  }

  var body: some View {
    SurfaceCard(padding: 14) {
      VStack(alignment: .leading, spacing: 12) {
        HStack(spacing: 12) {
          Image(systemName: heard ? "checkmark" : "mic.fill")
            .font(.system(size: 13, weight: .medium))
            .foregroundStyle(check.isListening ? AnyShapeStyle(.white) : AnyShapeStyle(.secondary))
            .frame(width: 30, height: 30)
            .background(heard ? AnyShapeStyle(Color.green) : check.isListening ? AnyShapeStyle(Color.accentColor)
                          : AnyShapeStyle(.quaternary), in: .circle)
            .accessibilityHidden(true)
          VStack(alignment: .leading, spacing: 2) {
            Text("Device Microphone")
              .font(.callout.weight(.medium))
            Text(verbatim: check.message)
              .font(.caption)
              .foregroundStyle(check.isProblem ? AnyShapeStyle(.orange) : AnyShapeStyle(.secondary))
              .fixedSize(horizontal: false, vertical: true)
          }
          Spacer(minLength: 8)
          action
            .controlSize(.small)
            .fixedSize()
        }
        LevelMeter(level: level, peak: peak)
          .opacity(check.isListening ? 1 : 0.55)
      }
    }
  }

  @ViewBuilder private var action: some View {
    switch check {
    case .off: Button("Turn On", action: turnOn)
    case .driverMissing: Button("Audio Settings…", action: openAudioSettings)
    case .noStream, .silent: EmptyView()
    case .ready, .failed: Button("Check Level", action: start)
    case .listening: Button("Stop", action: stop)
    case .denied: Button("Open Settings…") { MacPrivacyPane.microphone.open() }
    }
  }
}

/// A row of lights, with the loudest lately held.
private struct LevelMeter: View {
  let level: Float
  let peak: Float

  var body: some View {
    Canvas { context, size in
      let width: CGFloat = 5
      let count = max(2, Int((size.width + 3) / (width + 3)))
      let step = (size.width - width) / CGFloat(count - 1)
      let held = peak > 0 ? Int((Float(count) * peak).rounded(.up)) - 1 : -1
      for index in 0..<count {
        let place = Float(index + 1) / Float(count)
        let lit = level >= place || index == held
        let color: Color = !lit ? .secondary.opacity(0.2) : place > 0.85 ? .orange : .green
        let light = CGRect(x: CGFloat(index) * step, y: 0, width: width, height: size.height)
        context.fill(Path(roundedRect: light, cornerRadius: 2), with: .color(color))
      }
    }
    .frame(height: 12)
    .accessibilityElement()
    .accessibilityLabel(Text("Input Level"))
    .accessibilityValue(Text(verbatim: Double(level).formatted(.percent.precision(.fractionLength(0)))))
  }
}
