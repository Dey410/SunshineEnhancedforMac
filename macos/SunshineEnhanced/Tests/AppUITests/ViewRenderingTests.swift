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

  @Test func hostReadinessAndCompactLayout() async throws {
    let stub = ServiceStub.typical()
    stub.set("/api/config", #"{"status":true,"address_family":"both","hevc_mode":0,"sunshine_name":"Mac mini M4 – Living Room"}"#)
    stub.set("/api/history/sessions/active", """
      {"sessions":[{"uuid":"s1","client_name":"iPad Pro 11-inch (M4)","app_name":"Desktop","width":2752,"height":2064,
      "target_fps":120,"codec":"HEVC","uptime_seconds":2520,"actual_fps":119.6,"actual_bitrate_kbps":48211,
      "encode_latency_ms":4.2,"frame_interval_jitter_ms":8.5,"client_reported_losses":12,
      "connection_path":"beyond_network","layout":"exclusive","display_scale":200,
      "client_address":"2001:db8:1111:2222:3333:4444:5555:6666","mic_active":true}]}
      """)
    let model = await supervised(stub)
    await model.refreshLogs()
    #expect(DoctorSummary.complete(model))
    #expect(DoctorSummary.desktopAppPresent(in: model))
    try render(HomeView(model: model), width: 820, height: 560, name: "compact-active")
    try render(HomeView(model: model).environment(\.colorScheme, .dark), width: 1024, height: 720, name: "active-dark")
    stub.set("/api/history/sessions/active", #"{"sessions":[]}"#)
    stub.set("/api/session/status", #"{"status":true,"activeSessions":0,"appRunning":false,"paused":false}"#)
    stub.set("/api/clients/list", #"{"named_certs":[]}"#)
    stub.set("/api/apps", #"{"apps":[]}"#)
    // A refresh that meets another one is done again after it, so wait for what it brings.
    await model.refresh(full: true)
    #expect(await eventually { !DoctorSummary.desktopAppPresent(in: model) })
    #expect(model.appsLoaded)
    #expect(DoctorSummary.totalProblems(for: model) == 1)
    stub.set("/api/macos/permissions", #"{"screen_recording":"denied","accessibility":"denied","system_audio":"system_managed","local_network":"denied"}"#)
    await model.refresh(full: true)
    #expect(await eventually { model.permissions.hasActionableIssue })
    try render(HomeView(model: model), width: 820, height: 560, name: "compact-denied")
    try render(DiagnosticsView(model: model), width: 920, height: 720, name: "doctor-issues")
    stub.set("/api/apps", status: 503, "{}")
    await model.refresh(full: true)
    #expect(await eventually { !model.appsLoaded })
    #expect(!DoctorSummary.complete(model))
    model.apply(.stopped)
    #expect(!model.hostLoaded && !model.logsLoaded)
  }

  @Test func anUnstableConnectionShowsWhereItMatters() async throws {
    let stub = ServiceStub.typical()
    let now = Int(Date().timeIntervalSince1970)
    let rows = (0..<12).map { #"{"timestamp_unix":\#(now - 24 + $0 * 2),"actual_fps":119,"actual_bitrate_kbps":9000,"idr_requests":\#($0 * 4)}"# }
    stub.set("/api/history/sessions/active", """
      {"sessions":[{"uuid":"lossy","client_name":"iPad","app_name":"Desktop","width":2420,"height":1668,"target_fps":120,
      "codec":"HEVC","uptime_seconds":300,"actual_fps":119,"actual_bitrate_kbps":9000,"connection_path":"neighbor",
      "client_address":"::ffff:192.168.1.30","layout":"extended","idr_requests":48,"ref_invalidations":0}]}
      """)
    stub.set("/api/history/sessions/lossy", #"{"status":true,"uuid":"lossy","samples":[\#(rows.joined(separator: ","))]}"#)
    let model = await supervised(stub)
    await model.refreshLogs()
    let stream = try #require(model.streams.first { $0.uuid == "lossy" })
    #expect(model.health(of: stream).isUnstable && model.health(of: stream).total == 48)
    #expect(DoctorSummary.unstableStream(in: model)?.uuid == "lossy")
    let problems = DoctorSummary.totalProblems(for: model)
    #expect(problems == 1)

    let check = LinkCheck(date: Date(), streamID: "lossy", router: PingResult(sent: 60, roundTrips: Array(repeating: 1, count: 60)),
                          device: PingResult(sent: 60, roundTrips: Array(repeating: 4, count: 54)))
    for width in [820.0, 1000, 1500] {
      try render(DoctorView(model: model, linkCheck: check) { _ in }, width: width, height: 620, name: "doctor-unstable-\(Int(width))")
    }
    try render(HomeView(model: model), width: 820, height: 560, name: "home-unstable")
    try render(MenuBarPanel(model: model, opener: WindowOpener()), width: 336, height: 480, name: "panel-unstable")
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
    try render(DisplaysView(model: model), width: 820, height: 620, name: "displays-localnet-denied")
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

  @Test func homeDevicePanelAlwaysShowsTheSelectedDevice() async throws {
    let clients = (1...6).map { PairedClient(uuid: "u\($0)", name: "iPad \($0)") }
    #expect(DevicesPanel.shown(of: clients, selected: clients[1]).map(\.uuid) == ["u1", "u2", "u3", "u4"])
    #expect(DevicesPanel.shown(of: clients, selected: clients[5]).map(\.uuid) == ["u1", "u2", "u3", "u6"])
    #expect(DevicesPanel.shown(of: [], selected: nil).isEmpty)

    let stub = ServiceStub.typical()
    stub.set("/api/history/sessions/active", #"{"sessions":[]}"#)
    stub.set("/api/session/status", #"{"status":true,"activeSessions":0,"appRunning":false,"paused":false}"#)
    let list = (1...6).map {
      #"{"name":"iPad \#($0)","uuid":"u\#($0)","perm":119480064,"enabled":true,"virtual_display_layout":"\#($0 == 6 ? "exclusive" : "")"}"#
    }
    stub.set("/api/clients/list", #"{"named_certs":[\#(list.joined(separator: ","))]}"#)
    let model = await supervised(stub)
    try render(HomeView(model: model), width: 1024, height: 680, name: "home-many-devices")
    model.selectedDeviceID = "u6"
    try render(HomeView(model: model), width: 1024, height: 680, name: "home-device-replaces-main")
  }

  @Test func menuBarPanelListsTheDevicesSeenLast() {
    let clients = [100.0, nil, 400, 200, 300].enumerated().map { index, seen in
      PairedClient(uuid: "u\(index)", name: "iPad \(index)", lastSeen: seen.map { Date(timeIntervalSince1970: $0) })
    }
    #expect(PanelDevices.shown(of: clients).map(\.uuid) == ["u2", "u4", "u3"])
    #expect(PanelDevices.shown(of: Array(clients.prefix(2))).map(\.uuid) == ["u0", "u1"])
  }

  /// Home and the menu bar panel must not say a Mac is ready that can't stream.
  @Test func readinessNamesWhatIsMissing() async throws {
    let stub = ServiceStub.typical()
    stub.set("/api/history/sessions/active", #"{"sessions":[]}"#)
    stub.set("/api/session/status", #"{"status":true,"activeSessions":0,"appRunning":false,"paused":false}"#)
    let model = await supervised(stub)
    #expect(model.readiness.tone == .running && model.readiness.text != model.summary.short)
    #expect(!AttentionItem.all(in: model) { _ in }.contains { $0.id == "screen" })

    stub.set("/api/macos/permissions", #"{"screen_recording":"denied","accessibility":"granted","system_audio":"system_managed","local_network":"granted"}"#)
    await model.refresh(full: true)
    #expect(model.summary.tone == .running && model.readiness.tone == .busy)
    #expect(AttentionItem.all(in: model) { _ in }.contains { $0.id == "screen" && !$0.unknown })

    model.apply(.stopped)
    #expect(model.readiness.tone == .stopped && AttentionItem.all(in: model) { _ in }.isEmpty)
  }

  @Test func stageFollowsTheSessionsLayout() {
    #expect(ArrangementDiagram.Mode.of(layout: "exclusive", appName: "Desktop") == .replace)
    #expect(ArrangementDiagram.Mode.of(layout: "extended", appName: "Desktop · Replace") == .extend)
    #expect(ArrangementDiagram.Mode.of(appName: "Desktop · Replace") == .replace)
    #expect(ArrangementDiagram.Mode.of(appName: "桌面 · 替换主屏") == .replace)
    #expect(ArrangementDiagram.Mode.of(appName: "Desktop") == .extend)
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
        {"name":"Guest iPad","uuid":"u2","connected":false,"perm":50331648,"virtual_display_layout":"","display_mode":"2400x1600x100"}
      ]}
      """)
    let model = await supervised(stub)
    await model.refreshLogs()
    try render(DisplaysView(model: model), width: 920, height: 680, name: "displays-locked")
    try render(AppsView(model: model), width: 920, height: 680, name: "apps-modes")
    try render(DevicesView(model: model), width: 920, height: 740, name: "devices-connected")
    model.selectedDeviceID = "u2"
    try render(DevicesView(model: model), width: 920, height: 740, name: "devices-view-only")
    try render(DevicesView(model: model), width: 820, height: 560, name: "devices-compact")
    stub.set("/api/clients/list", """
      {"shared_options":true,"named_certs":[
        {"name":"iPad Pro 11\\"","uuid":"u1","connected":true,"perm":119480064,"virtual_display_layout":"extended"},
        {"name":"Guest iPad","uuid":"u2","enabled":false,"perm":119480064,"virtual_display_layout":"extended"}
      ]}
      """)
    await model.refresh(full: true)
    #expect(await eventually { model.sharesClientOptions == true })
    try render(DevicesView(model: model), width: 1200, height: 740, name: "devices-shared")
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

    try render(SettingsView(model: model, loginItem: loginItem), width: 560, height: 680, name: "settings-window",
               expectNoVerticalScroller: true)
    try render(GeneralSettings(model: model, loginItem: loginItem), width: 560, height: 620, name: "settings-general",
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
    try render(GeneralSettings(model: model, loginItem: loginItem), width: 560, height: 680, name: "settings-general-refused")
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
    // crash if StreamConsole re-evaluates before HomeView tears it down.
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
    try render(AppsView(model: model), width: 820, height: 560, name: "apps-compact")
    try render(DisplaysView(model: model), width: 1024, height: 680, name: "displays")
    try render(HomeView(model: model), width: 1024, height: 720, name: "dashboard")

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

    // DoctorSummary unifies sidebar badge and DoctorView problem count.
    #expect(DoctorSummary.deniedPermissionsCount(in: model) == 2)
    #expect(DoctorSummary.totalProblems(for: model) == 2)

    let editTarget = AppEditTarget(
      index: nil,
      app: AppEntry(name: "Sample", detached: ["open -a Safari"], prepCmds: [AppPrepCommand(doCmd: "echo pre", undoCmd: "echo post")])
    )
    let screens = [
      TestScreen(id: 1, name: "Studio Display", visibleFrame: CGRect(x: 0, y: 0, width: 1920, height: 1080)),
      TestScreen(id: 9, name: "SunshineEnhanced", isDevice: true, visibleFrame: CGRect(x: -1210, y: 0, width: 1210, height: 834)),
    ]
    let tests = TestWindows(screens: { screens }, show: { _ in })
    tests.refreshScreens()
    try render(ToolboxView(model: model, windows: tests), width: 820, height: 508, name: "tools-toolbox")
    try render(TouchPencilTestWindow(), width: 560, height: 420, name: "touch-pencil-window")
    try render(LatencyClockWindow(), width: 560, height: 290, name: "latency-clock-window")
    try render(FramePacingTestWindow(), width: 560, height: 280, name: "frame-pacing-window")
    try render(AppEditorSheet(model: model, target: editTarget), width: 500, height: 600, name: "app-editor-create")
    try render(GlobalPrepCommandsSheet(model: model), width: 500, height: 420, name: "global-prep-commands")
    var device = try #require(model.clients.first)
    try render(DeviceCommandsSheet(model: model, client: device), width: 500, height: 520, name: "device-commands")
    stub.set("/api/apps", """
      {"apps":[{"name":"Desktop (Auto)","uuid":"A","virtual-display-layout":"automatic","allow-client-commands":false},
               {"name":"Desktop (Extend)","uuid":"B","virtual-display-layout":"extended","allow-client-commands":false}]}
      """)
    await model.refresh(full: true)
    #expect(model.appsSkippingDeviceCommands.count == 2)
    device.doCmds = [ClientCommandEntry(cmd: ShortcutCommand.command(for: "Lights Off"))]
    try render(DeviceCommandsSheet(model: model, client: device, initialShortcuts: ["Lights Off"]),
               width: 500, height: 560, name: "device-commands-skipped")
    let page = try #require(await model.sessionHistory(offset: 0, limit: HistoryPages.size, device: nil))
    try render(SessionHistoryView(model: model, initialPages: HistoryPages(firstPage: page)), width: 920, height: 620,
               name: "tools-history")
    let ended = try #require(page.first { $0.endTime != nil })
    try render(SessionHistoryView(model: model, initialPages: HistoryPages(firstPage: page), initialSession: ended),
               width: 820, height: 508, name: "tools-history-stream")
    let samples = (0..<600).map {
      SessionSample(timestamp: ended.startTime.addingTimeInterval(Double($0) * 2), actualFps: 60, actualBitrateKbps: 8000,
                    encodeLatencyMs: $0 % 200 == 7 ? 40 : 8)
    }
    try render(StreamDetailPane(model: model, session: ended, initialDetail: SessionDetail(summary: ended, samples: samples)),
               width: 520, height: 620, name: "tools-history-stream-samples")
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

    // 1. Streaming state (one expanded stream). The header and the menu rows alone take about 170.
    let streamingModel = await supervised(.typical())
    let streamController = NSHostingController(rootView: MenuBarPanel(model: streamingModel, opener: opener))
    let stream = try snapshotController(streamController, name: "popover-streaming")
    #expect(stream.min.height > 300 && stream.fitting.height > 300 && stream.windowSize.height > 300,
            "Streaming MenuBarPanel collapsed: \(stream)")
    #expect(stream.scrollViews == 0, "Single-stream MenuBarPanel should hug without a ScrollView")

    // 2. Idle state (paired devices + switches)
    let idleStub = ServiceStub.typical()
    idleStub.set("/api/history/sessions/active", #"{"sessions":[]}"#)
    idleStub.set("/api/session/status", #"{"status":true,"activeSessions":0,"appRunning":false,"paused":false,"appName":""}"#)
    let idleModel = await supervised(idleStub)
    let idleController = NSHostingController(rootView: MenuBarPanel(model: idleModel, opener: opener))
    let idle = try snapshotController(idleController, name: "popover-idle")
    #expect(idle.min.height > 290 && idle.fitting.height > 290 && idle.fitting.height < 420 && idle.windowSize.height > 290,
            "Idle MenuBarPanel unexpected size: \(idle)")
    #expect(idle.scrollViews == 0, "Idle MenuBarPanel should hug without a ScrollView")

    // 3. Overflow state (4 streams + pairing + restart banner -> capped at 440 body + header/footer)
    let overflowStub = ServiceStub.typical()
    overflowStub.set("/api/history/sessions/active", """
      {"sessions":[{"uuid":"s1","client_name":"iPad Pro","app_name":"Desktop","width":2752,"height":2064,
      "target_fps":120,"codec":"HEVC","uptime_seconds":2520,"actual_fps":119.6,"actual_bitrate_kbps":48211},
      {"uuid":"s2","client_name":"iPad Air","app_name":"Desktop · Replace","width":2360,"height":1640,"target_fps":60,"codec":"H264",
      "uptime_seconds":30,"actual_fps":59.8,"actual_bitrate_kbps":24000},
      {"uuid":"s3","client_name":"iPad mini","app_name":"Desktop","uptime_seconds":30,"actual_fps":60,"actual_bitrate_kbps":20000},
      {"uuid":"s4","client_name":"iPhone","app_name":"Desktop","uptime_seconds":30,"actual_fps":60,"actual_bitrate_kbps":20000}]}
      """)
    overflowStub.set("PATCH /api/config", #"{"status":true,"appliedNow":false,"deferred":false,"restartRequired":true}"#)
    let overflowModel = await supervised(overflowStub)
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
    let reopened = NSHostingController(rootView: MenuBarPanel(model: dynamicModel, opener: opener))
    let reopenedHeight = reopened.sizeThatFits(in: CGSize(width: 336, height: CGFloat.greatestFiniteMagnitude)).height
    #expect(afterHeight != beforeHeight && abs(afterHeight - reopenedHeight) <= 1,
            "Dynamic idle->streaming height should follow: before=\(beforeHeight), after=\(afterHeight), reopened=\(reopenedHeight)")
    dynamicWindow.close()
  }
}
