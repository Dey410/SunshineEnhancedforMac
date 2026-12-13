import AppKit
import SwiftUI

/// A test that runs in a window of its own.
public enum TestTool: String, CaseIterable, Identifiable, Sendable {
  case latencyClock, touchPad, framePacing

  public var id: Self { self }

  var title: String {
    switch self {
    case .latencyClock: String(localized: "Latency Test Clock")
    case .touchPad: String(localized: "Touch & Apple Pencil Pad")
    case .framePacing: String(localized: "Frame Pacing & A/V Sync")
    }
  }

  var idealSize: CGSize {
    switch self {
    case .latencyClock: CGSize(width: 760, height: 360)
    case .touchPad: CGSize(width: 900, height: 620)
    case .framePacing: CGSize(width: 760, height: 360)
    }
  }

  var minSize: CGSize {
    switch self {
    case .latencyClock: CGSize(width: 500, height: 260)
    case .touchPad: CGSize(width: 520, height: 400)
    case .framePacing: CGSize(width: 500, height: 250)
    }
  }
}

/// A screen a test can open on.
struct TestScreen: Equatable, Identifiable {
  let id: CGDirectDisplayID
  let name: String
  /// Whether the service made it for a device (`vendor_id` and `product_id` in
  /// src/platform/macos/virtual_display.mm).
  var isDevice = false
  let visibleFrame: CGRect

  /// The screens that are on, the one with the menu bar first.
  @MainActor static func current() -> [TestScreen] {
    NSScreen.screens.compactMap { screen in
      guard let id = screen.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? CGDirectDisplayID else {
        return nil
      }
      return TestScreen(id: id, name: screen.localizedName,
                        isDevice: CGDisplayVendorNumber(id) == 0x5650 && CGDisplayModelNumber(id) == 1,
                        visibleFrame: screen.visibleFrame)
    }
  }
}

/// Opens the tests on the screens they are for, and closes them again.
@MainActor
@Observable
public final class TestWindows {
  /// The screens that are on now.
  private(set) var screens: [TestScreen] = []
  /// The screens each open test is on.
  private(set) var openScreens: [TestTool: [CGDirectDisplayID]] = [:]

  /// Called when a test window opens and when one closes, to show the app in the Dock meanwhile.
  @ObservationIgnored public var onOpen: (@MainActor () -> Void)?
  @ObservationIgnored public var onClose: (@MainActor () -> Void)?

  private struct Place: Hashable {
    let tool: TestTool
    let screen: CGDirectDisplayID
  }

  @ObservationIgnored private var windows: [Place: NSWindow] = [:]
  @ObservationIgnored private var observers: [Place: CloseObserver] = [:]
  @ObservationIgnored private let readScreens: @MainActor () -> [TestScreen]
  @ObservationIgnored private let show: @MainActor (NSWindow) -> Void
  @ObservationIgnored private var watchesScreens = false

  public convenience init() {
    self.init(screens: TestScreen.current)
  }

  /// - Parameter show: Brings a window on screen; tests keep theirs off it.
  init(screens: @escaping @MainActor () -> [TestScreen],
       show: @escaping @MainActor (NSWindow) -> Void = { $0.makeKeyAndOrderFront(nil) }) {
    readScreens = screens
    self.show = show
  }

  /// Where a test belongs: the clock on this Mac's screen and the device's, to compare them, and
  /// the others on the device's, or on this Mac's when there is none.
  static func places(for tool: TestTool, among screens: [TestScreen]) -> [TestScreen] {
    let device = screens.first(where: \.isDevice)
    let mac = screens.first { !$0.isDevice }
    switch tool {
    case .latencyClock: return [mac, device].compactMap { $0 }
    case .touchPad, .framePacing: return [device ?? mac].compactMap { $0 }
    }
  }

  /// The middle of a screen, at the test's size or what fits.
  static func frame(for tool: TestTool, in visible: CGRect) -> CGRect {
    let size = CGSize(width: min(tool.idealSize.width, (visible.width * 0.9).rounded(.down)),
                      height: min(tool.idealSize.height, (visible.height * 0.9).rounded(.down)))
    return CGRect(x: (visible.midX - size.width / 2).rounded(), y: (visible.midY - size.height / 2).rounded(),
                  width: size.width, height: size.height)
  }

  func isOpen(_ tool: TestTool) -> Bool {
    openScreens[tool]?.isEmpty == false
  }

  /// Read the screens again, and close tests whose screen is gone: macOS would pile them up on
  /// the one that is left.
  func refreshScreens() {
    if !watchesScreens {
      watchesScreens = true
      NotificationCenter.default.addObserver(
        forName: NSApplication.didChangeScreenParametersNotification, object: nil, queue: .main
      ) { [weak self] _ in
        MainActor.assumeIsolated { self?.refreshScreens() }
      }
    }
    let now = readScreens()
    if now != screens { screens = now }
    for place in windows.keys where !now.contains(where: { $0.id == place.screen }) {
      windows[place]?.close()
    }
  }

  /// Open a test on its screens, or bring it forward where it is open.
  func open(_ tool: TestTool, deviceName: String? = nil) {
    refreshScreens()
    for screen in Self.places(for: tool, among: screens) {
      let place = Place(tool: tool, screen: screen.id)
      if let window = windows[place] {
        show(window)
        continue
      }
      let name = screen.isDevice ? deviceName ?? screen.name : screen.name
      let window = NSWindow(contentRect: Self.frame(for: tool, in: screen.visibleFrame),
                            styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
      window.isReleasedWhenClosed = false
      window.isRestorable = false
      window.tabbingMode = .disallowed
      window.contentView = NSHostingView(rootView: TestWindowContent(tool: tool, screenName: name))
      // After the content, which clears them.
      window.title = tool.title
      window.subtitle = name
      window.contentMinSize = tool.minSize
      window.setFrame(Self.frame(for: tool, in: screen.visibleFrame), display: false)
      let observer = CloseObserver { [weak self] in self?.closed(place) }
      window.delegate = observer
      observers[place] = observer
      windows[place] = window
      openScreens[tool, default: []].append(screen.id)
      onOpen?()
      show(window)
    }
  }

  /// Close a test on every screen.
  func close(_ tool: TestTool) {
    for (place, window) in windows where place.tool == tool {
      window.close()
    }
  }

  /// The window a test has on a screen.
  func window(_ tool: TestTool, on screen: CGDirectDisplayID) -> NSWindow? {
    windows[Place(tool: tool, screen: screen)]
  }

  private func closed(_ place: Place) {
    guard let window = windows.removeValue(forKey: place) else { return }
    observers[place] = nil
    openScreens[place.tool]?.removeAll { $0 == place.screen }
    // Ends the test's animation and sound, which would go on in a closed window.
    window.contentView = nil
    onClose?()
  }
}

/// Tells when its window closes, by its button or otherwise.
private final class CloseObserver: NSObject, NSWindowDelegate {
  private let onClose: @MainActor () -> Void

  init(onClose: @escaping @MainActor () -> Void) {
    self.onClose = onClose
  }

  func windowWillClose(_ notification: Notification) {
    onClose()
  }
}

private struct TestWindowContent: View {
  let tool: TestTool
  let screenName: String

  var body: some View {
    switch tool {
    case .latencyClock: LatencyClockWindow(screenName: screenName)
    case .touchPad: TouchPencilTestWindow()
    case .framePacing: FramePacingTestWindow()
    }
  }
}

/// High-precision millisecond clock + color phase strip for glass-to-glass latency photography.
/// The same one is open on this Mac's screen and on the device's.
public struct LatencyClockWindow: View {
  var screenName: String?
  @State private var alwaysOnTop = false

  private static let formatter: DateFormatter = {
    let f = DateFormatter()
    f.dateFormat = "HH:mm:ss.SSS"
    return f
  }()

  public init(screenName: String? = nil) {
    self.screenName = screenName
  }

  public var body: some View {
    VStack(spacing: 16) {
      HStack {
        // Tells the two clocks in the photo apart.
        Text(verbatim: screenName ?? TestTool.latencyClock.title)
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
            .font(.system(size: 92, weight: .bold, design: .monospaced))
            .monospacedDigit()
            .minimumScaleFactor(0.4)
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

          Text("Take one photo of both screens. The difference between the two times is the delay.")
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
        MetricTile(title: "Coordinates", value: String(format: "%.0f, %.0f", telemetry.x, telemetry.y))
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
