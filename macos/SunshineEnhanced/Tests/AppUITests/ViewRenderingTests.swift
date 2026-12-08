import AppKit
import Foundation
import HostKit
import SwiftUI
import Testing

@testable import AppUI

/// Lays out every view offscreen in the states the model goes through, so each branch of their
/// bodies runs. With SUNSHINE_ENHANCED_SNAPSHOTS set to a folder, it also saves a picture of each
/// view there for a person to look over.
@MainActor
@Suite(.serialized) struct ViewRenderingTests {
  private nonisolated static let endpoint = APIEndpoint.loopback(port: 47990, token: "tok", certSHA256: "")
  private nonisolated static let addresses = HostAddresses(lanIPv4: "192.168.1.20", globalIPv6: "2408:8207:1234::20")

  /// A model of an app that runs its own service, which is in the given state.
  private func supervised(_ stub: ServiceStub = .typical(), state: ServiceSupervisor.State = .running(endpoint),
                          drivers: AudioDriverStatus = AudioDriverStatus(virtualSpeakerInstalled: true, virtualMicrophoneInstalled: true))
    async -> AppModel {
    let launch = ServiceProcess.Launch(executable: URL(fileURLWithPath: "/nonexistent"), environment: [:])
    let model = AppModel(mode: .supervised(launch), computerName: "Mac mini", makeClient: { _ in stub.client },
                         readAddresses: { Self.addresses }, readAudioDrivers: { drivers })
    model.apply(state)
    if case .running = state {
      #expect(await eventually { model.config != nil })
    }
    return model
  }

  /// Lays the view out at the given size and, when asked, saves a picture of it.
  private func render(_ view: some View, width: CGFloat, height: CGFloat, name: String,
                      expectNoVerticalScroller: Bool = false) throws {
    let host = NSHostingView(rootView: view.frame(width: width, height: height).background(.background))
    host.frame = CGRect(x: 0, y: 0, width: width, height: height)
    let window = NSWindow(contentRect: host.frame, styleMask: [.titled], backing: .buffered, defer: false)
    window.isReleasedWhenClosed = false
    window.contentView = host
    host.layoutSubtreeIfNeeded()
    #expect(host.fittingSize.width > 0 && host.fittingSize.height > 0, "\(name) has no size")
    if expectNoVerticalScroller {
      for scrollView in allScrollViews(in: host) {
        #expect(!scrollView.hasVerticalScroller, "\(name) should not show a vertical scrollbar")
      }
    }
    if let folder = ProcessInfo.processInfo.environment["SUNSHINE_ENHANCED_SNAPSHOTS"] {
      host.display()
      let picture = try #require(host.bitmapImageRepForCachingDisplay(in: host.bounds))
      host.cacheDisplay(in: host.bounds, to: picture)
      let png = try #require(picture.representation(using: .png, properties: [:]))
      try png.write(to: URL(fileURLWithPath: folder).appending(path: "\(name).png"))
    }
    window.close()
  }

  private func allScrollViews(in view: NSView) -> [NSScrollView] {
    var result: [NSScrollView] = []
    if let scrollView = view as? NSScrollView {
      result.append(scrollView)
    }
    for subview in view.subviews {
      result.append(contentsOf: allScrollViews(in: subview))
    }
    return result
  }

  private func renderAll(_ model: AppModel, name: String) throws {
    let opener = WindowOpener()
    let panelHeight: CGFloat = model.streams.isEmpty ? 500 : 660
    try render(HomeView(model: model), width: 920, height: 680, name: "home-\(name)")
    try render(MenuBarPanel(model: model, opener: opener), width: 336, height: panelHeight, name: "panel-\(name)")
    try render(MenuBarLabel(model: model, opener: opener), width: 28, height: 22, name: "label-\(name)")
  }

  @Test func streamingWithEverythingToShow() async throws {
    let stub = ServiceStub.typical()
    stub.set("PATCH /api/config", #"{"status":true,"appliedNow":false,"deferred":false,"restartRequired":true}"#)
    let model = await supervised(stub)
    model.handle(ServiceEvent(kind: .pinRequired, name: ""))
    await model.setUSBWiredStreaming(false)
    #expect(model.restartNeeded && model.pairingRequested && model.streams.count == 1)
    try renderAll(model, name: "streaming")
    try render(MainWindowView(model: model), width: 960, height: 680, name: "window-streaming")
  }

  @Test func twoStreams() async throws {
    let stub = ServiceStub.typical()
    stub.set("/api/history/sessions/active", """
      {"sessions":[{"uuid":"s1","client_name":"iPad Pro","app_name":"Desktop","width":2752,"height":2064,
      "target_fps":120,"codec":"HEVC","uptime_seconds":2520,"actual_fps":119.6,"actual_bitrate_kbps":48211},
      {"uuid":"s2","client_name":"iPad Air","app_name":"Desktop · Replace","width":2360,"height":1640,"target_fps":60,"codec":"H264",
      "uptime_seconds":30,"actual_fps":59.8,"actual_bitrate_kbps":24000}]}
      """)
    let model = await supervised(stub)
    #expect(model.streams.count == 2)
    try renderAll(model, name: "two-streams")
  }

  @Test func pausedSessionAndDeniedPermissions() async throws {
    let stub = ServiceStub.typical()
    stub.set("/api/history/sessions/active", #"{"sessions":[]}"#)
    stub.set("/api/session/status", #"{"status":true,"activeSessions":0,"appRunning":true,"paused":true,"appName":"Desktop"}"#)
    stub.set("/api/macos/permissions", #"{"status":true,"screen_recording":"denied","accessibility":"denied","system_audio":"system_managed","local_network":"denied"}"#)
    let model = await supervised(stub)
    #expect(model.isPausedSession)
    try renderAll(model, name: "paused-denied")
    try render(AppsView(model: model), width: 920, height: 680, name: "apps-localnet-denied")
  }

  @Test func runningWithNothingYet() async throws {
    let stub = ServiceStub.typical()
    stub.set("/api/history/sessions/active", #"{"sessions":[]}"#)
    stub.set("/api/session/status", #"{"status":true,"activeSessions":0,"appRunning":false,"paused":false,"appName":""}"#)
    stub.set("/api/history/sessions", #"{"sessions":[]}"#)
    stub.set("/api/config", #"{"status":true,"stream_mic":"disabled","address_family":"both"}"#)
    let model = await supervised(stub)
    #expect(model.streams.isEmpty && model.recent.isEmpty)
    try renderAll(model, name: "idle")
  }

  @Test(arguments: [
    ("stopped", ServiceSupervisor.State.stopped), ("starting", .starting), ("stopping", .stopping),
    ("failed", .failed(.signaled(SIGSEGV))), ("missing", .unavailable(.alreadyRunning)),
  ])
  func serviceNotRunning(name: String, state: ServiceSupervisor.State) async throws {
    let model = await supervised(state: state)
    try renderAll(model, name: name)
  }

  @Test func attachedToAServiceItDoesntRun() async throws {
    let stub = ServiceStub.typical()
    let model = AppModel(mode: .attached(Self.endpoint), computerName: "Mac mini", makeClient: { _ in stub.client },
                         readAddresses: { HostAddresses() })
    model.activate()
    #expect(await eventually { model.config != nil })
    try renderAll(model, name: "attached")
  }

  @Test func desktopDevicesAndLogsViews() async throws {
    let stub = ServiceStub.typical()
    stub.set("/api/clients/list", """
      {"named_certs":[
        {"name":"iPad Pro 11\\"","uuid":"u1","connected":true,"perm":119480064,"virtual_display_layout":"extended"},
        {"name":"Guest iPad","uuid":"u2","connected":false,"perm":50331648,"virtual_display_layout":""}
      ]}
      """)
    let model = await supervised(stub)
    await model.refreshLogs()
    try render(AppsView(model: model), width: 920, height: 680, name: "apps-modes")
    try render(DevicesView(model: model), width: 920, height: 740, name: "devices-connected")
    model.selectedDeviceID = "u2"
    try render(DevicesView(model: model), width: 920, height: 740, name: "devices-view-only")
    try render(PairingSheet(model: model), width: 400, height: 340, name: "pairing-sheet")
    if let firstRecent = model.recent.first {
      let detail = await model.loadSessionDetail(uuid: firstRecent.uuid)
      try render(SessionDetailSheet(model: model, session: firstRecent, initialDetail: detail),
                 width: 540, height: 420, name: "session-detail")
    }
    try render(LogsView(model: model), width: 920, height: 620, name: "logs-populated")

    let emptyStub = ServiceStub.typical()
    emptyStub.set("/api/clients/list", #"{"named_certs":[]}"#)
    emptyStub.set("/api/logs", "")
    let emptyModel = await supervised(emptyStub)
    try render(DevicesView(model: emptyModel), width: 920, height: 620, name: "devices-empty")
    try render(LogsView(model: emptyModel), width: 920, height: 620, name: "logs-empty")
  }

  @Test func settingsAllFiveTabs() async throws {
    let stub = ServiceStub.typical()
    stub.set("PATCH /api/config", #"{"status":true,"appliedNow":false,"deferred":true,"restartRequired":false}"#)
    let model = await supervised(stub, drivers: AudioDriverStatus(virtualSpeakerInstalled: false, virtualMicrophoneInstalled: true))
    await model.setStreamMicrophone(false)
    let loginItem = LoginItem(plistName: "io.github.Dey410.sunshine-enhanced.tests.plist", role: .normal) {}
    #expect(!loginItem.isEnabled && !loginItem.needsApproval && loginItem.error == nil)

    try render(SettingsView(model: model, loginItem: loginItem), width: 560, height: 540, name: "settings-window",
               expectNoVerticalScroller: true)
    try render(GeneralSettings(model: model, loginItem: loginItem), width: 560, height: 480, name: "settings-general",
               expectNoVerticalScroller: true)
    try render(DisplaySettings(model: model), width: 560, height: 700, name: "settings-display",
               expectNoVerticalScroller: true)
    try render(DisplaySettings(model: model, initialShowAdvanced: true), width: 560, height: 640,
               name: "settings-display-advanced")
    try render(AudioSettings(model: model), width: 560, height: 500, name: "settings-audio",
               expectNoVerticalScroller: true)
    try render(NetworkSettings(model: model), width: 560, height: 600, name: "settings-network",
               expectNoVerticalScroller: true)
    try render(PrivacyMoreSettings(model: model), width: 560, height: 420, name: "settings-privacy",
               expectNoVerticalScroller: true)
  }

  @Test func launchdRefusedOpenAtLogin() async throws {
    let model = await supervised()
    let loginItem = LoginItem(service: FakeLoginService(status: .enabled), role: .normal) {}
    loginItem.launchdDidntStartAgent()
    #expect(loginItem.refusedByLaunchd)
    try render(HomeView(model: model, loginItem: loginItem), width: 920, height: 740, name: "home-login-refused")
    try render(MainWindowView(model: model, loginItem: loginItem), width: 960, height: 740,
               name: "window-login-refused")
    try render(GeneralSettings(model: model, loginItem: loginItem), width: 560, height: 440, name: "settings-general-refused")
  }

  @Test func streamEndsWhileHomeViewIsDisplayed() async throws {
    let stub = ServiceStub.typical()
    let model = await supervised(stub)
    #expect(model.streams.count == 1)

    let host = NSHostingView(rootView: HomeView(model: model).frame(width: 920, height: 680))
    host.frame = CGRect(x: 0, y: 0, width: 920, height: 680)
    let window = NSWindow(contentRect: host.frame, styleMask: [.titled], backing: .buffered, defer: false)
    window.isReleasedWhenClosed = false
    window.contentView = host
    host.layoutSubtreeIfNeeded()
    try await Task.sleep(for: .milliseconds(50))

    // Ending the active stream clears model.streams while HomeView is live; SwiftUI must not
    // crash if ActiveStreamHeroCard re-evaluates before HomeView tears it down.
    stub.set("/api/history/sessions/active", #"{"sessions":[]}"#)
    stub.set("/api/session/status", #"{"status":true,"activeSessions":0,"appRunning":false,"paused":false,"appName":""}"#)
    await model.refresh(full: false)
    #expect(model.streams.isEmpty)
    try await Task.sleep(for: .milliseconds(50))
    host.layoutSubtreeIfNeeded()

    // Start streaming again, then stop the service directly (clears streams + samples + hostStats).
    let activePayload = """
      {"sessions":[{"uuid":"s1","client_name":"iPad Pro","app_name":"Desktop","width":2752,"height":2064,
      "target_fps":120,"codec":"HEVC","uptime_seconds":120,"actual_fps":119.8,"actual_bitrate_kbps":45000}]}
      """
    stub.set("/api/history/sessions/active", activePayload)
    await model.refresh(full: false)
    #expect(model.streams.count == 1)
    try await Task.sleep(for: .milliseconds(50))
    host.layoutSubtreeIfNeeded()

    model.apply(.stopped)
    #expect(model.streams.isEmpty)
    try await Task.sleep(for: .milliseconds(50))
    host.layoutSubtreeIfNeeded()
    window.close()
  }

  @Test func appsDiagnosticsToolboxOnboardingAndCommandPaletteRender() async throws {
    let stub = ServiceStub.typical()
    stub.set("/api/apps", """
      {"apps":[
        {"uuid":"a1","name":"Desktop","virtual-display-layout":"automatic"},
        {"uuid":"a2","name":"Desktop · Extend","virtual-display-layout":"extended"},
        {"uuid":"a3","name":"Safari","detached":["open -a \\"/Applications/Safari.app\\""]}
      ]}
      """)
    let model = await supervised(stub)
    await model.refreshLogs()

    try render(AppsView(model: model), width: 920, height: 640, name: "apps-library")

    model.selectedDiagnosticsTab = .doctor
    try render(DiagnosticsView(model: model), width: 920, height: 680, name: "tools-doctor")
    model.selectedDiagnosticsTab = .toolbox
    try render(DiagnosticsView(model: model), width: 920, height: 680, name: "tools-toolbox")
    model.selectedDiagnosticsTab = .logs
    try render(DiagnosticsView(model: model), width: 920, height: 680, name: "tools-logs")

    try render(OnboardingSheet(model: model), width: 540, height: 420, name: "onboarding-sheet")
    try render(CommandPaletteSheet(model: model) {}, width: 520, height: 380, name: "command-palette")

    let tones: [(String, StatusSummary.Tone)] = [
      ("running", .running), ("streaming", .streaming), ("paused", .paused),
      ("busy", .busy), ("stopped", .stopped), ("problem", .problem),
    ]
    let iconShowcase = VStack(spacing: 12) {
      HStack(spacing: 18) {
        ForEach(tones, id: \.0) { label, tone in
          VStack(spacing: 4) {
            Image(nsImage: MenuBarIcon.image(for: tone))
              .renderingMode(.template)
              .foregroundStyle(.primary)
            Text(verbatim: label).font(.caption2)
          }
        }
      }
      .padding(12)
      .background(Color.white, in: .rect(cornerRadius: 8))
      .environment(\.colorScheme, .light)

      HStack(spacing: 18) {
        ForEach(tones, id: \.0) { label, tone in
          VStack(spacing: 4) {
            Image(nsImage: MenuBarIcon.image(for: tone))
              .renderingMode(.template)
              .foregroundStyle(.white)
            Text(verbatim: label).font(.caption2).foregroundStyle(.white)
          }
        }
      }
      .padding(12)
      .background(Color(red: 0.08, green: 0.45, blue: 0.68), in: .rect(cornerRadius: 8))
    }
    .padding(14)
    try render(iconShowcase, width: 420, height: 180, name: "menubar-icons")
  }

  @Test func pointerTelemetrySafeOnNonTabletMouseAndNewSheetsRender() async throws {
    // Regression test: accessing event.tilt on a non-tablet NSEvent throws NSInternalInconsistencyException.
    let mouseEvent = try #require(NSEvent.mouseEvent(
      with: .leftMouseDragged,
      location: NSPoint(x: 42, y: 84),
      modifierFlags: [],
      timestamp: 0,
      windowNumber: 0,
      context: nil,
      eventNumber: 1,
      clickCount: 1,
      pressure: 0
    ))
    let telemetry = PointerTelemetry.from(event: mouseEvent, at: NSPoint(x: 42, y: 84), strokes: 1)
    #expect(telemetry.x == 42 && telemetry.y == 84)
    #expect(telemetry.tiltX == 0 && telemetry.tiltY == 0)
    #expect(telemetry.strokes == 1)

    let stub = ServiceStub.typical()
    stub.set("/api/macos/permissions", #"{"status":true,"screen_recording":"denied","accessibility":"granted","system_audio":"system_managed","local_network":"denied"}"#)
    let drivers = AudioDriverStatus(virtualSpeakerInstalled: true, virtualMicrophoneInstalled: true, needsUpdate: true)
    let model = await supervised(stub, drivers: drivers)
    await model.refreshLogs()

    // DoctorSummary unifies sidebar badge and DoctorPane problem count.
    #expect(DoctorSummary.deniedPermissionsCount(in: model) == 2)
    #expect(DoctorSummary.totalProblems(for: model) == 2)

    let editTarget = AppEditTarget(
      index: nil,
      app: AppEntry(name: "Sample", detached: ["open -a Safari"], prepCmds: [AppPrepCommand(doCmd: "echo pre", undoCmd: "echo post")])
    )
    try render(TouchPencilTestWindow(), width: 560, height: 420, name: "touch-pencil-window")
    try render(LatencyClockWindow(), width: 560, height: 290, name: "latency-clock-window")
    try render(FramePacingTestWindow(), width: 560, height: 280, name: "frame-pacing-window")
    try render(AppEditorSheet(model: model, target: editTarget), width: 480, height: 560, name: "app-editor-create")
    try render(OnboardingSheet(model: model, initialStep: 1), width: 540, height: 420, name: "onboarding-audio-update")
  }

  /// Regression test: MenuBarExtra(.window) sizes its popover from NSHostingController's intrinsic /
  /// min / fitting size (no fixed outer height). The body section must never collapse to zero height
  /// when idle, streaming, overflowing into scroll mode, or transitioning between states.
  @Test func menuBarPanelIntrinsicPopoverSizing() async throws {
    let opener = WindowOpener()

    func snapshotController(_ controller: NSHostingController<MenuBarPanel>, name: String) throws -> (min: CGSize, max: CGSize, fitting: CGSize, windowSize: CGSize, scrollViews: Int) {
      let minSize = controller.sizeThatFits(in: CGSize(width: 336, height: 0))
      let maxSize = controller.sizeThatFits(in: CGSize(width: 336, height: CGFloat.greatestFiniteMagnitude))
      let window = NSWindow(contentViewController: controller)
      window.isReleasedWhenClosed = false
      controller.view.layoutSubtreeIfNeeded()
      let fitting = controller.view.fittingSize
      let windowSize = window.contentRect(forFrameRect: window.frame).size
      let scrollCount = allScrollViews(in: controller.view).count
      if let folder = ProcessInfo.processInfo.environment["SUNSHINE_ENHANCED_SNAPSHOTS"] {
        controller.view.display()
        let picture = try #require(controller.view.bitmapImageRepForCachingDisplay(in: controller.view.bounds))
        controller.view.cacheDisplay(in: controller.view.bounds, to: picture)
        let png = try #require(picture.representation(using: .png, properties: [:]))
        try png.write(to: URL(fileURLWithPath: folder).appending(path: "\(name).png"))
      }
      window.close()
      return (minSize, maxSize, fitting, windowSize, scrollCount)
    }

    // 1. Streaming state (1 active stream + LiveTuning + QuickActionTiles)
    let streamingModel = await supervised(.typical())
    let streamController = NSHostingController(rootView: MenuBarPanel(model: streamingModel, opener: opener))
    let stream = try snapshotController(streamController, name: "popover-streaming")
    #expect(stream.min.height > 400 && stream.fitting.height > 400 && stream.windowSize.height > 400,
            "Streaming MenuBarPanel collapsed: \(stream)")
    #expect(stream.scrollViews == 0, "Single-stream MenuBarPanel should hug without a ScrollView")

    // 2. Idle state (status box + QuickActionTiles)
    let idleStub = ServiceStub.typical()
    idleStub.set("/api/history/sessions/active", #"{"sessions":[]}"#)
    idleStub.set("/api/session/status", #"{"status":true,"activeSessions":0,"appRunning":false,"paused":false,"appName":""}"#)
    let idleModel = await supervised(idleStub)
    let idleController = NSHostingController(rootView: MenuBarPanel(model: idleModel, opener: opener))
    let idle = try snapshotController(idleController, name: "popover-idle")
    #expect(idle.min.height > 290 && idle.fitting.height > 290 && idle.fitting.height < 420 && idle.windowSize.height > 290,
            "Idle MenuBarPanel unexpected size: \(idle)")
    #expect(idle.scrollViews == 0, "Idle MenuBarPanel should hug without a ScrollView")

    // 3. Overflow state (2 streams + pairing + restart banner -> capped at 440 body + header/footer)
    let twoStub = ServiceStub.typical()
    twoStub.set("/api/history/sessions/active", """
      {"sessions":[{"uuid":"s1","client_name":"iPad Pro","app_name":"Desktop","width":2752,"height":2064,
      "target_fps":120,"codec":"HEVC","uptime_seconds":2520,"actual_fps":119.6,"actual_bitrate_kbps":48211},
      {"uuid":"s2","client_name":"iPad Air","app_name":"Desktop · Replace","width":2360,"height":1640,"target_fps":60,"codec":"H264",
      "uptime_seconds":30,"actual_fps":59.8,"actual_bitrate_kbps":24000}]}
      """)
    twoStub.set("PATCH /api/config", #"{"status":true,"appliedNow":false,"deferred":false,"restartRequired":true}"#)
    let overflowModel = await supervised(twoStub)
    overflowModel.handle(ServiceEvent(kind: .pinRequired, name: ""))
    await overflowModel.setUSBWiredStreaming(false)
    let overflowController = NSHostingController(rootView: MenuBarPanel(model: overflowModel, opener: opener))
    let overflow = try snapshotController(overflowController, name: "popover-overflow")
    #expect(overflow.min.height > 580 && overflow.fitting.height > 580 && overflow.fitting.height <= 680 && overflow.windowSize.height > 580,
            "Overflow MenuBarPanel unexpected size: \(overflow)")
    #expect(overflow.scrollViews >= 1, "Overflow MenuBarPanel should switch into ScrollView when exceeding maxHeight")

    // 4. Dynamic state transitions inside a single already-mounted NSHostingController
    let dynamicStub = ServiceStub.typical()
    dynamicStub.set("/api/history/sessions/active", #"{"sessions":[]}"#)
    dynamicStub.set("/api/session/status", #"{"status":true,"activeSessions":0,"appRunning":false,"paused":false,"appName":""}"#)
    let dynamicModel = await supervised(dynamicStub)
    let dynamicController = NSHostingController(rootView: MenuBarPanel(model: dynamicModel, opener: opener))
    let dynamicWindow = NSWindow(contentViewController: dynamicController)
    dynamicWindow.isReleasedWhenClosed = false
    dynamicController.view.layoutSubtreeIfNeeded()
    let beforeHeight = dynamicController.view.fittingSize.height
    #expect(beforeHeight > 290 && beforeHeight < 420, "Dynamic initial idle height: \(beforeHeight)")

    dynamicStub.set("/api/history/sessions/active", """
      {"sessions":[{"uuid":"s1","client_name":"iPad pro","app_name":"Desktop","width":2752,"height":2064,
      "target_fps":120,"codec":"HEVC","uptime_seconds":120,"actual_fps":120.0,"actual_bitrate_kbps":45000}]}
      """)
    dynamicStub.set("/api/session/status", #"{"status":true,"activeSessions":1,"appRunning":true,"paused":false,"appName":"Desktop"}"#)
    dynamicModel.handle(ServiceEvent(kind: .streamStarted, name: "Desktop"))
    #expect(await eventually { dynamicModel.streams.count == 1 })
    await Task.yield()
    dynamicController.view.layoutSubtreeIfNeeded()
    let afterHeight = dynamicController.view.fittingSize.height
    #expect(afterHeight > beforeHeight + 120, "Dynamic idle->streaming height should grow: before=\(beforeHeight), after=\(afterHeight)")
    dynamicWindow.close()
  }
}
