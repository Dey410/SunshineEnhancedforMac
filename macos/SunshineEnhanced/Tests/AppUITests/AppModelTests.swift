import Foundation
import HostKit
import Testing

@testable import AppUI

private let fingerprint = "a0c40da354d5d02981377eaf1a4e6aadc531b088abfcde25a1a0b6620c6ddfef"
private let endpoint = APIEndpoint.loopback(port: 47990, token: "tok", certSHA256: fingerprint)

@MainActor
private func attachedModel(_ stub: ServiceStub, addresses: HostAddresses = HostAddresses(lanIPv4: "10.0.0.2")) -> AppModel {
  AppModel(mode: .attached(endpoint), computerName: "Mac mini", makeClient: { _ in stub.client },
           readAddresses: { addresses })
}

@MainActor
@Suite struct AppModelTests {
  @Test func slowUpdateCheckDiscardsStaleReleasesOnFailure() async {
    let stub = ServiceStub.typical()
    let path = "/api/updates/status"
    let model = attachedModel(stub)
    model.activate()
    stub.set(path, #"{"last_check":"ok","latest_release":{"version":"2"}}"#)
    await model.checkForUpdates()
    #expect(model.updateStatus?.latestRelease?.version == "2")
    stub.set(path, #"{"checking":true}"#)
    let check = Task { await model.checkForUpdates() }
    try? await Task.sleep(for: .milliseconds(4300))
    #expect(model.checkingUpdates)
    #expect(model.updateStatus == nil)
    stub.set(path, #"{"last_check":"unavailable","latest_release":{"version":"2"}}"#)
    await check.value
    #expect(model.updateStatus?.lastCheck == .unavailable)
    #expect(model.updateStatus?.latestRelease == nil)
    #expect(!model.checkingUpdates)
  }

  @Test(arguments: [("桌面", "extended", "exclusive"), ("Desktop", "exclusive", "extended")])
  func restoreSkipsNamedDesktopWithEditedLayout(name: String, layout: String, other: String) async throws {
    let stub = ServiceStub.typical()
    stub.set("/api/apps", """
      {"apps":[{"name":"\(name)","virtual-display-layout":"\(layout)"},
               {"name":"Other","virtual-display-layout":"\(other)"}]}
      """)
    stub.set("POST /api/apps/system/desktop/restore", status: 400, #"{"status":false}"#)
    stub.set("POST /api/apps", #"{"status":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.phase == .running })
    #expect(DoctorSummary.desktopAppPresent(in: model))
    #expect(model.apps.first?.desktopMode == layout)
    await model.restoreMissingBuiltInDesktops()
    #expect(stub.count("/api/apps/system/desktop/restore") == 0)
    let saves = stub.requests.filter { $0.method == "POST" && $0.path == "/api/apps" }
    #expect(saves.count == 1)
    let request = try #require(saves.first)
    let body = try #require(try JSONSerialization.jsonObject(with: request.body) as? [String: Any])
    #expect(body["virtual-display-layout"] as? String == layout)
    #expect(model.notice == nil)
  }

  @Test func systemDesktopMatchesRestoreEndpoint() {
    #expect(AppEntry(name: "Desktop", cmd: "custom").isSystemDesktop)
    #expect(AppEntry(name: "桌面", detached: ["custom"]).isSystemDesktop)
    #expect(AppEntry(name: "Primary", virtualDisplayLayout: "automatic").isSystemDesktop)
    #expect(!AppEntry(name: "Custom", cmd: "custom", virtualDisplayLayout: "automatic").isSystemDesktop)
    #expect(!AppEntry(name: "Custom", detached: ["custom"], virtualDisplayLayout: "automatic").isSystemDesktop)
    #expect(!AppEntry(name: "Desktop · Extend", virtualDisplayLayout: "extended").isSystemDesktop)
  }

  @Test(arguments: [true, false])
  func idleRefreshKeepsLastSnapshotUntilServiceChanges(attached: Bool) async {
    let stub = ServiceStub.typical()
    stub.set("/api/history/sessions/active", #"{"sessions":[]}"#)
    stub.set("/api/session/status", #"{"activeSessions":0,"paused":false}"#)
    let launch = ServiceProcess.Launch(executable: URL(fileURLWithPath: "/nonexistent"), environment: [:])
    let mode: AppModel.Mode = attached ? .attached(endpoint) : .supervised(launch)
    let model = AppModel(mode: mode, computerName: "Mac mini", makeClient: { _ in stub.client },
                         readAddresses: { HostAddresses() }, readAudioDrivers: { AudioDriverStatus() })
    if attached {
      model.activate()
    } else {
      model.apply(.running(endpoint))
    }
    #expect(await eventually { model.hostLoaded && !model.loadingHost })
    await model.refreshLogs()
    #expect(DoctorSummary.complete(model))
    let permissions = model.permissions
    #expect(permissions.screenRecording == .granted)

    stub.set("/api/config", status: 503, "{}")
    await model.refresh(full: true)
    #expect(model.phase == .running)
    #expect(model.hostLoaded && model.appsLoaded && model.hostName == "Studio")
    #expect(!DoctorSummary.complete(model))

    stub.set("/api/config", #"{"status":true,"sunshine_name":"Updated"}"#)
    stub.set("/api/macos/permissions", status: 503, "{}")
    await model.refresh(full: true)
    #expect(model.hostName == "Updated")
    #expect(model.permissions == permissions)
    #expect(!DoctorSummary.complete(model))

    stub.set("/api/macos/permissions", #"{"screen_recording":"denied","accessibility":"granted","local_network":"granted","system_audio":"system_managed"}"#)
    await model.refresh(full: true)
    #expect(model.permissions.screenRecording == .denied)
    #expect(DoctorSummary.complete(model))
    if !attached {
      model.apply(.stopped)
      #expect(!model.hostLoaded && !model.appsLoaded)
      #expect(model.permissions.screenRecording == .unknown)
    }
  }

  @Test func attachedModelReadsEverything() async {
    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    #expect(model.phase == .starting)
    #expect(!model.canControlService)
    model.activate()
    #expect(await eventually { model.phase == .running && model.config != nil })

    #expect(model.streams.map(\.id) == ["s1"])
    #expect(model.recent.map(\.id) == ["h1", "h2", "h3", "h4", "h5"])  // the running one is a current stream
    #expect(model.clients.map(\.uuid) == ["u1", "u2"])
    #expect(model.config == ServiceConfig(hostName: "Studio", usbWiredStreaming: true))
    #expect(model.hostName == "Studio")
    #expect(model.addresses == HostAddresses(lanIPv4: "10.0.0.2"))
    #expect(model.summary.tone == .streaming)
    #expect(stub.requests.first { $0.path == "/api/history/sessions" }.map { _ in true } == true)
  }

  @Test func hostNameFallsBackToTheMacsName() async {
    let stub = ServiceStub.typical()
    stub.set("/api/config", #"{"status":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })
    #expect(model.hostName == "Mac mini")
  }

  @Test func attachedServiceThatDoesntAnswerIsUnreachable() async {
    let stub = ServiceStub()
    stub.set("/api/history/sessions/active", status: 500, "{}")
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.phase == .unreachable })
    #expect(model.summary.tone == .problem)
  }

  @Test func refreshWithoutAServiceDoesNothing() async {
    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    await model.refresh(full: true)
    #expect(stub.requests.isEmpty)
  }

  @Test func quickRefreshReadsOnlyStreams() async {
    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })
    let before = stub.count("/api/config")
    await model.refresh(full: false)
    // The refresh from activating may still run, and this one then follows it.
    #expect(await eventually { stub.count("/api/history/sessions/active") >= 2 })
    #expect(stub.count("/api/config") == before)
  }

  @Test func refreshAskedForMeanwhileRunsAfter() async {
    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    model.activate()
    // The first full refresh is under way; these queue up behind it and run once, as a full one.
    await model.refresh(full: false)
    await model.refresh(full: true)
    #expect(await eventually { stub.count("/api/config") >= 2 })
  }

  @Test func disconnectEndsTheMatchingDevice() async throws {
    let stub = ServiceStub.typical()
    stub.set("POST /api/clients/disconnect", #"{"status":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { !model.streams.isEmpty })
    await model.disconnect(model.streams[0])
    let request = try #require(stub.requests.first { $0.path == "/api/clients/disconnect" })
    #expect(try JSONSerialization.jsonObject(with: request.body) as? [String: String] == ["uuid": "u1"])
    #expect(model.notice == nil)
  }

  @Test func disconnectWithoutAKnownDeviceSaysSo() async {
    let stub = ServiceStub.typical()
    stub.set("/api/clients/list", #"{"named_certs":[]}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { !model.streams.isEmpty })
    await model.disconnect(model.streams[0])
    #expect(model.notice?.contains("iPad") == true)
    #expect(stub.count("/api/clients/disconnect") == 0)
    model.dismissNotice()
    #expect(model.notice == nil)
  }

  @Test func failedDisconnectSaysSo() async {
    let stub = ServiceStub.typical()
    stub.set("POST /api/clients/disconnect", status: 500, "{}")
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { !model.streams.isEmpty })
    await model.disconnect(model.streams[0])
    #expect(model.notice == "Couldn't disconnect iPad.")
  }

  @Test func streamsMatchTheirDevice() {
    let stream = ActiveSession(uuid: "s", clientName: "iPad", appName: "", width: 0, height: 0, targetFps: 0,
                               codec: "", uptimeSeconds: 0, actualFps: 0, actualBitrateKbps: 0)
    let iPad = PairedClient(uuid: "u1", name: "iPad", connected: true)
    let mac = PairedClient(uuid: "u2", name: "Mac", connected: true)
    let other = PairedClient(uuid: "u3", name: "Phone", connected: true)
    let offline = PairedClient(uuid: "u4", name: "iPad", connected: false)
    #expect(AppModel.clientUUID(for: stream, among: [iPad, mac, offline]) == "u1")
    #expect(AppModel.clientUUID(for: stream, among: [other]) == "u3")  // the only one streaming
    #expect(AppModel.clientUUID(for: stream, among: [other, mac]) == nil)
    #expect(AppModel.clientUUID(for: stream, among: [iPad, PairedClient(uuid: "u5", name: "iPad", connected: true)]) == nil)
    #expect(AppModel.clientUUID(for: stream, among: [offline]) == nil)
  }

  @Test func usbChangeAsksForARestart() async throws {
    let stub = ServiceStub.typical()
    stub.set("PATCH /api/config", #"{"status":true,"appliedNow":false,"deferred":false,"restartRequired":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })
    await model.setUSBWiredStreaming(false)
    #expect(model.config?.usbWiredStreaming == false)
    #expect(model.restartNeeded)
    let request = try #require(stub.requests.first { $0.method == "PATCH" })
    #expect(try JSONSerialization.jsonObject(with: request.body) as? [String: String] ==
      ["usb_wired_streaming_enabled": "disabled"])
  }

  @Test func keepingTheMacAwakeIsRememberedAndEndsWithTheService() throws {
    let suiteName = "io.github.Dey410.sunshine-enhanced.tests.\(UUID().uuidString)"
    let defaults = try #require(UserDefaults(suiteName: suiteName))
    defer { defaults.removePersistentDomain(forName: suiteName) }
    let launch = ServiceProcess.Launch(executable: URL(fileURLWithPath: "/nonexistent"), environment: [:])
    func model() -> AppModel {
      AppModel(mode: .supervised(launch), computerName: "Mac mini",
               makeClient: { _ in ServiceStub.typical().client }, onboardingDefaults: defaults)
    }

    let first = model()
    first.apply(.running(endpoint))
    #expect(!first.keepsMacAwake && !first.holdsOffIdleSleep)
    first.setKeepsMacAwake(true)
    #expect(first.holdsOffIdleSleep)
    first.apply(.stopped)
    #expect(first.keepsMacAwake && !first.holdsOffIdleSleep)

    // The next launch remembers it and applies it once the service is on.
    let second = model()
    #expect(second.keepsMacAwake && !second.holdsOffIdleSleep)
    second.apply(.running(endpoint))
    #expect(second.holdsOffIdleSleep)
    second.setKeepsMacAwake(false)
    #expect(!second.holdsOffIdleSleep && !model().keepsMacAwake)
  }

  @Test func microphoneChangeDuringAStreamWaitsForIt() async {
    let stub = ServiceStub.typical()
    stub.set("PATCH /api/config", #"{"status":true,"appliedNow":false,"deferred":true,"restartRequired":false}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })
    await model.setStreamMicrophone(false)
    #expect(model.config?.streamMicrophone == false)
    #expect(!model.restartNeeded)
    #expect(model.deferredPending)
    #expect(model.notice == nil)
    model.dismissDeferred()
    #expect(!model.deferredPending)
  }

  @Test func settingChangeAppliedAtOnceSaysNothing() async {
    let stub = ServiceStub.typical()
    stub.set("PATCH /api/config", #"{"status":true,"appliedNow":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })
    await model.setStreamMicrophone(true)
    #expect(model.notice == nil)
    #expect(!model.restartNeeded)
  }

  @Test func globalPrepCommandsAreSavedAsAListAndRemovedWhenEmpty() async throws {
    let stub = ServiceStub.typical()
    stub.set("PATCH /api/config", #"{"status":true,"appliedNow":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })
    func sent() throws -> [String: String]? {
      let request = try #require(stub.requests.last { $0.method == "PATCH" })
      return try JSONSerialization.jsonObject(with: request.body) as? [String: String]
    }

    #expect(await model.setGlobalPrepCommands([AppPrepCommand(doCmd: "echo a", undoCmd: "echo b"), AppPrepCommand()]))
    #expect(try sent() == ["global_prep_cmd": #"[{"do":"echo a","undo":"echo b"}]"#])
    #expect(model.config?.globalPrepCmds.map(\.doCmd) == ["echo a"])
    #expect(await model.setGlobalPrepCommands([]))
    #expect(try sent() == ["global_prep_cmd": ""])
    #expect(model.config?.globalPrepCmds.isEmpty == true)

    stub.set("PATCH /api/config", status: 500, "{}")
    #expect(await model.setGlobalPrepCommands([AppPrepCommand(doCmd: "echo a")]) == false)
    #expect(model.notice == "Couldn't change the setting.")
  }

  @Test func historyRetentionIsSavedAndReadBack() async throws {
    let stub = ServiceStub.typical()
    stub.set("PATCH /api/config", #"{"status":true,"appliedNow":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })
    #expect(model.config?.historyDays == 0)
    #expect(await model.setHistoryDays(90))
    let request = try #require(stub.requests.last { $0.method == "PATCH" })
    #expect(try JSONSerialization.jsonObject(with: request.body) as? [String: String] == ["session_history_ttl_days": "90"])
    #expect(model.config?.historyDays == 90)
    #expect(ServiceConfig(values: ["session_history_ttl_days": "30"]).historyDays == 30)
  }

  @Test func openingHistoryNarrowsItToTheDevice() async {
    let model = attachedModel(ServiceStub.typical())
    model.activate()
    #expect(await eventually { !model.clients.isEmpty })
    model.openHistory(device: model.clients[0])
    #expect(model.selectedPage == .logs && model.selectedDiagnosticsTab == .history)
    #expect(model.historyDeviceID == model.clients[0].uuid)
    model.openHistory()
    #expect(model.historyDeviceID == nil)
  }

  @Test func deviceCommandsAreSavedAndTurnedOn() async throws {
    let stub = ServiceStub.typical()
    stub.set("/api/clients/list", #"{"named_certs":[{"name":"iPad","uuid":"u1","connected":false,"perm":1,"allow_client_commands":false,"display_mode":"2560x1440x60"}]}"#)
    stub.set("POST /api/clients/update", #"{"status":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { !model.clients.isEmpty })
    #expect(await model.setClientCommands(model.clients[0], connect: ["/bin/a", "/bin/b"], disconnect: ["/bin/c"]))
    let request = try #require(stub.requests.last { $0.path == "/api/clients/update" })
    let body = try #require(try JSONSerialization.jsonObject(with: request.body) as? [String: Any])
    #expect((body["do"] as? [[String: Any]])?.compactMap { $0["cmd"] as? String } == ["/bin/a", "/bin/b"])
    #expect((body["undo"] as? [[String: Any]])?.compactMap { $0["cmd"] as? String } == ["/bin/c"])
    #expect(body["allow_client_commands"] as? Bool == true)
    #expect(body["display_mode"] as? String == "2560x1440x60", "other settings stay")

    stub.set("POST /api/clients/update", #"{"status":false}"#)
    #expect(await model.setClientCommands(model.clients[0], connect: [], disconnect: []) == false)
    #expect(model.notice == "Couldn't save changes for iPad.")
  }

  @Test func deviceCommandsCanBeAllowedInEveryApp() async throws {
    let stub = ServiceStub.typical()
    stub.set("/api/apps", """
      {"apps":[{"name":"Desktop","uuid":"A","virtual-display-layout":"automatic","allow-client-commands":false},
               {"name":"Safari","uuid":"B"},
               {"name":"Music","uuid":"C","allow-client-commands":false,"gamepad":"auto"}]}
      """)
    stub.set("POST /api/apps", #"{"status":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.apps.count == 3 })
    // The service runs them unless an entry says otherwise.
    #expect(model.appsSkippingDeviceCommands.map(\.name) == ["Desktop", "Music"])
    #expect(await model.allowDeviceCommandsInAllApps())
    let saves = try stub.requests.filter { $0.method == "POST" && $0.path == "/api/apps" }
      .compactMap { try JSONSerialization.jsonObject(with: $0.body) as? [String: Any] }
    #expect(saves.compactMap { $0["index"] as? Int } == [0, 2])
    #expect(saves.allSatisfy { $0["allow-client-commands"] as? Bool == true })
    #expect(saves.last?["gamepad"] as? String == "auto")
  }

  @Test func deviceDisplayModeIsSavedAndCleared() async throws {
    let stub = ServiceStub.typical()
    stub.set("POST /api/clients/update", #"{"status":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { !model.clients.isEmpty })
    func sent() throws -> String? {
      let request = try #require(stub.requests.last { $0.path == "/api/clients/update" })
      return (try JSONSerialization.jsonObject(with: request.body) as? [String: Any])?["display_mode"] as? String
    }

    await model.setClientDisplayMode(model.clients[0], mode: ClientDisplayMode(width: 2560, height: 1440, refreshRate: 120))
    #expect(try sent() == "2560x1440x120")
    await model.setClientDisplayMode(model.clients[0], mode: nil)
    #expect(try sent() == "")
  }

  @Test func streamEventsReachTheNotifierOnce() {
    let model = attachedModel(ServiceStub.typical())
    var notices: [StreamNotice] = []
    model.onStreamActivity = { notices.append($0) }
    for (kind, name) in [(ServiceEvent.Kind.streamStarted, "Desktop"), (.clientConnected, "iPad"), (.streamStarted, "Desktop"),
                         (.streamPaused, "Desktop"), (.streamPaused, "Desktop")] {
      model.handle(ServiceEvent(kind: kind, name: name))
    }
    #expect(notices.count == 2)
    #expect(notices.first == .started(device: "iPad", app: "Desktop"))
  }

  @Test func failedSettingChangeSaysSo() async {
    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })
    stub.set("PATCH /api/config", status: 500, "{}")
    await model.setUSBWiredStreaming(true)
    #expect(model.notice == "Couldn't change the setting.")
  }

  @Test func settingChangesWithoutAServiceDoNothing() async {
    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    await model.setUSBWiredStreaming(true)
    await model.disconnect(ActiveSession(uuid: "s", clientName: "", appName: "", width: 0, height: 0, targetFps: 0,
                                         codec: "", uptimeSeconds: 0, actualFps: 0, actualBitrateKbps: 0))
    #expect(stub.requests.isEmpty)
    #expect(model.notice == nil)
  }

  @Test func attachedRestartAsksTheService() async {
    let stub = ServiceStub.typical()
    stub.set("POST /api/restart", #"{"status":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })
    model.restartService()
    #expect(await eventually { stub.count("/api/restart") == 1 })
    #expect(model.notice == nil)
  }

  @Test func failedAttachedRestartSaysSo() async {
    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })
    model.restartService()
    #expect(await eventually { model.notice == "Couldn't restart the service." })
  }

  @Test func pairingRequestShowsUntilPairedOrTimedOut() async {
    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    var notified = 0
    model.onPairingRequest = { notified += 1 }
    model.pairingTimeout = .milliseconds(100)

    model.handle(ServiceEvent(kind: .pinRequired, name: ""))
    #expect(model.pairingRequested)
    #expect(notified == 1)
    model.handle(ServiceEvent(kind: .paired, name: "iPad"))
    #expect(!model.pairingRequested)

    model.handle(ServiceEvent(kind: .pinRequired, name: ""))
    #expect(await eventually { !model.pairingRequested })
    #expect(notified == 2)

    model.handle(ServiceEvent(kind: .pinRequired, name: ""))
    model.acknowledgePairingRequest()
    #expect(!model.pairingRequested)
  }

  @Test func streamEventsRefresh() async {
    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })
    let full = stub.count("/api/config")
    model.handle(ServiceEvent(kind: .streamStopped, name: "Desktop"))
    #expect(await eventually { stub.count("/api/config") == full + 1 })
    let quick = stub.count("/api/history/sessions/active")
    model.handle(ServiceEvent(kind: .streamPaused, name: "Desktop"))
    #expect(await eventually { stub.count("/api/history/sessions/active") == quick + 1 })
    model.handle(ServiceEvent(kind: .streamStarted, name: "Desktop"))
    model.handle(ServiceEvent(kind: .clientConnected, name: "iPad"))
    #expect(await eventually { stub.count("/api/config") >= full + 2 })
  }

  @Test func openSurfacesPollAndClosedOnesDont() async {
    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    model.pollInterval = .milliseconds(20)
    model.activate()
    #expect(await eventually { model.config != nil })

    model.surfaceAppeared()
    model.surfaceAppeared()
    let start = stub.count("/api/history/sessions/active")
    #expect(await eventually { stub.count("/api/history/sessions/active") >= start + 3 })
    model.surfaceDisappeared()
    #expect(await eventually { stub.count("/api/history/sessions/active") >= start + 5 })  // one still open
    model.surfaceDisappeared()
    model.surfaceDisappeared()  // one too many is ignored
    try? await Task.sleep(for: .milliseconds(60))
    let stopped = stub.count("/api/history/sessions/active")
    try? await Task.sleep(for: .milliseconds(100))
    #expect(stub.count("/api/history/sessions/active") == stopped)
  }

  @Test func supervisorStatesReachTheModel() async {
    let stub = ServiceStub.typical()
    let model = AppModel(mode: .supervised(.init(executable: URL(fileURLWithPath: "/bin/false"))),
                         computerName: "Mac mini", makeClient: { _ in stub.client }, readAddresses: { HostAddresses() })
    #expect(model.canControlService)
    #expect(model.phase == .stopped)

    model.apply(.running(endpoint))
    #expect(model.phase == .running)
    #expect(model.endpoint == endpoint)
    #expect(await eventually { model.streams.count == 1 })

    model.apply(.starting)
    #expect(model.phase == .starting)
    #expect(model.endpoint == nil)
    #expect(model.streams.isEmpty)

    model.apply(.failed(.exited(code: 1)))
    #expect(model.phase == .failed(.exited(code: 1)))
    model.apply(.unavailable(.spawn(errno: ENOENT)))
    #expect(model.phase == .missing)
    model.apply(.stopping)
    #expect(model.phase == .stopping)
    model.apply(.stopped)
    #expect(model.phase == .stopped)
    #expect(!model.restartNeeded)
  }

  @Test func supervisedServiceStartsStopsAndShutsDown() async throws {
    let stub = ServiceStub.typical()
    let readyLine = #"{"type":"ready","https_port":47990,"cert_sha256":"\#(fingerprint)"}"#
    let script = """
      IFS= read -r line <&3
      printf '%s\\n' '\(readyLine)' >&3
      printf '%s\\n' '{"type":"pin_required"}' >&3
      exec /bin/sleep 30
      """
    let model = AppModel(
      mode: .supervised(.init(executable: URL(fileURLWithPath: "/bin/sh"), arguments: ["-c", script, "fake-service"],
                              environment: [:])),
      computerName: "Mac mini", makeClient: { _ in stub.client }, readAddresses: { HostAddresses() })
    model.activate()
    model.activate()  // a second call changes nothing
    #expect(await eventually { model.phase == .running })
    #expect(await eventually { model.pairingRequested })
    #expect(await eventually { model.streams.count == 1 })

    model.stopService()
    #expect(await eventually { model.phase == .stopped })
    model.startService()
    #expect(await eventually { model.phase == .running })
    let before = try #require(model.endpoint)
    model.restartService()
    // A restarted service gets a new token.
    #expect(await eventually { model.phase == .running && model.endpoint != nil && model.endpoint != before })

    let done = AsyncStream<Void>.makeStream()
    model.shutdown { done.continuation.finish() }
    for await _ in done.stream {}
    #expect(await eventually { model.phase == .stopped })
  }

  @Test func shutdownWithoutAServiceCompletesAtOnce() async {
    let model = attachedModel(ServiceStub())
    let done = AsyncStream<Void>.makeStream()
    model.shutdown { done.continuation.finish() }
    for await _ in done.stream {}
    model.startService()
    model.stopService()
    #expect(model.phase == .starting)
  }

  @Test func environmentPicksTheMode() {
    let attached = AppModel.fromEnvironment(
      ["SUNSHINE_ENHANCED_ATTACH": "https://127.0.0.1:47990", "SUNSHINE_ENHANCED_TOKEN": "tok",
       "SUNSHINE_ENHANCED_CERT_SHA256": fingerprint.uppercased()],
      computerName: "Mac")
    #expect(!attached.canControlService)

    let bundled = AppModel.fromEnvironment(["XPC_SERVICE_NAME": "io.github.Dey410.sunshine-enhanced"], computerName: "Mac")
    #expect(bundled.canControlService)
    #expect(bundled.phase == .stopped)

    // Half an attach configuration runs the service instead.
    let incomplete = AppModel.fromEnvironment(["SUNSHINE_ENHANCED_ATTACH": "https://127.0.0.1:47990"], computerName: "Mac")
    #expect(incomplete.canControlService)
  }

  @Test func pausedSessionAndEndPausedSessionWork() async {
    let stub = ServiceStub.typical()
    stub.set("/api/history/sessions/active", #"{"sessions":[]}"#)
    stub.set("/api/session/status", #"{"status":true,"activeSessions":0,"appRunning":true,"paused":true,"appName":"Desktop"}"#)
    stub.set("POST /api/apps/close", #"{"status":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.isPausedSession })
    #expect(model.summary.tone == .paused)

    await model.endPausedSession()
    #expect(stub.count("/api/apps/close") == 1)
  }

  @Test func pairValidatesPinAndSubmits() async throws {
    let stub = ServiceStub.typical()
    stub.set("POST /api/pin", #"{"status":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })

    let badPin = await model.pair(pin: "12", name: "iPad")
    #expect(badPin != nil)
    #expect(stub.count("/api/pin") == 0)

    let ok = await model.pair(pin: "4821", name: "iPad Air")
    #expect(ok == nil)
    let req = try #require(stub.requests.first { $0.path == "/api/pin" })
    let body = try #require(try JSONSerialization.jsonObject(with: req.body) as? [String: String])
    #expect(body == ["pin": "4821", "name": "iPad Air"])
  }

  @Test func clientEditsAndUnpairCallAPI() async throws {
    let stub = ServiceStub.typical()
    stub.set("POST /api/clients/update", #"{"status":true}"#)
    stub.set("POST /api/clients/unpair", #"{"status":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { !model.clients.isEmpty })
    let device = model.clients[0]

    await model.renameClient(device, to: "iPad Pro M4")
    await model.setClientScale(device, percent: 150)
    await model.setClientLayout(device, layout: "exclusive")
    await model.setClientPermission(device, mask: .touchAndPen, enabled: false)
    await model.allowAllPermissions(device)
    #expect(stub.count("/api/clients/update") == 5)

    await model.unpair(device)
    #expect(stub.count("/api/clients/unpair") == 1)
  }

  @Test func extendedConfigSettersAndPortValidation() async {
    let stub = ServiceStub.typical()
    stub.set("PATCH /api/config", #"{"status":true,"appliedNow":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })

    await model.setHostName("Studio Max")
    #expect(model.config?.hostName == "Studio Max")
    await model.setDefaultScale(175)
    #expect(model.config?.virtualDisplayScale == 175)
    await model.setHevcMode(2)
    #expect(model.config?.hevcMode == 2)
    await model.setMaxBitrateKbps(80_000)
    #expect(model.config?.maxBitrateKbps == 80_000)
    await model.setKeepVirtualDisplayWhilePaused(false)
    #expect(model.config?.keepVirtualDisplayWhilePaused == false)
    await model.setNativePenTouch(false)
    #expect(model.config?.nativePenTouch == false)
    await model.setStreamAudio(false)
    #expect(model.config?.streamAudio == false)
    await model.setIPv6Enabled(true)
    #expect(model.config?.ipv6Enabled == true)
    await model.setMinLogLevel("debug")
    #expect(model.config?.minLogLevel == "debug")

    await model.setBasePort(80)
    #expect(model.notice == "Port must be between 1029 and 65514.")
    model.dismissNotice()
    await model.setBasePort(48000)
    #expect(model.config?.basePort == 48000)
  }

  @Test func logsSurfacePollsAndCrossSurfaceNavigationWorks() async {
    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    model.pollInterval = .milliseconds(20)
    model.activate()
    #expect(await eventually { model.config != nil })

    model.logsSurfaceAppeared()
    #expect(await eventually { model.logEntries.count == 3 })
    model.logsSurfaceDisappeared()

    model.openPairingFlow()
    #expect(model.selectedPage == .devices)
    #expect(model.pairingSheetPresented)
    model.openSettings(tab: .network)
    #expect(model.selectedSettingsTab == .network)
    model.showDevice(id: "u2")
    #expect(model.selectedDeviceID == "u2")
  }

  @Test func otpDisplayLayoutSessionDeleteAndExtendedControlsWork() async throws {
    let stub = ServiceStub.typical()
    stub.set("POST /api/otp", #"{"status":true,"otp":"9134","ip":"10.0.0.2","name":"Studio"}"#)
    stub.set("PUT /api/clients/display-layout", """
      {"status":true,"version":1,"nodes":[{"id":"1","label":"Built-in Display","kind":"physical","active":true,"primary":true}],
      "layout":{"version":1,"placements":{"u1":{"anchor_kind":"physical","anchor_id":"1","edge":"below","alignment":"center","gap_px":0}}}}
      """)
    stub.set("DELETE /api/history/sessions/h1", #"{"status":"ok","uuid":"h1"}"#)
    stub.set("POST /api/apps/system/desktop/restore", #"{"status":true}"#)
    stub.set("POST /api/clients/update", #"{"status":true}"#)
    stub.set("PATCH /api/config", #"{"status":true,"appliedNow":true}"#)

    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil })
    #expect(model.hostStats.cpuPercent == 18.4)
    #expect(model.displayEdge(for: "u1") == .right)

    // OTP validation & generation
    let (badOtp, badErr) = await model.requestOTP(passphrase: "123", deviceName: "")
    #expect(badOtp == nil && badErr != nil)
    let (otp, err) = await model.requestOTP(passphrase: "1234", deviceName: "iPad")
    #expect(otp?.otp == "9134" && err == nil)

    // Display layout update
    await model.setClientDisplayEdge("u1", edge: .below)
    #expect(model.displayEdge(for: "u1") == .below)

    // History detail & delete
    let detail = await model.loadSessionDetail(uuid: "h1")
    #expect(detail?.samples.count == 12)
    // Without this the service sends only the last hour of a long stream.
    #expect(stub.requests.last { $0.path == "/api/history/sessions/h1" }?.query == "full=1")
    #expect(await model.deleteSession(uuid: "h1"))

    // Desktop restore & per-client fine controls
    await model.restoreSystemDesktopApp()
    #expect(stub.count("/api/apps/system/desktop/restore") == 1)

    let dev = model.clients[0]
    await model.setClientEnabled(dev, enabled: false)
    await model.setClientAllowSleep(dev, allowed: false)
    await model.setClientPrefer10BitSdr(dev, enabled: true)
    #expect(stub.count("/api/clients/update") == 3)

    // Extended settings
    await model.setLocale("zh")
    #expect(model.languageChangePending)
    await model.setPausedVirtualDisplayTimeout(1800)
    #expect(model.config?.pausedVirtualDisplayTimeoutSecs == 1800)
    await model.setLidCloseEndsStreams(true)
    #expect(model.config?.lidCloseEndsStreams == true)
    await model.setDisplayOffOnClientDisconnect(true)
    #expect(model.config?.displayOffOnClientDisconnect == true)
    await model.setUPnP(true)
    #expect(model.config?.upnp == true)
    await model.setEnablePairing(false)
    #expect(model.config?.enablePairing == false)
    await model.setEnableDiscovery(false)
    #expect(model.config?.enableDiscovery == false)
  }

  @Test func clientUuidTelemetryLatencyLaunchErrorAndPerDeviceHistoryWork() async {
    let explicit = ActiveSession(
      uuid: "s-explicit", clientName: "Duplicate", appName: "Desktop", width: 2752, height: 2064,
      targetFps: 120, codec: "HEVC", uptimeSeconds: 10, actualFps: 120, actualBitrateKbps: 40000,
      encodeLatencyMs: 5.5, clientUuid: "u-exact", connectionPath: "usb", layout: "extended",
      displayScale: 200, clientAddress: "169.254.1.2", micActive: true
    )
    #expect(AppModel.clientUUID(for: explicit, among: []) == "u-exact")

    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil && !(model.samples["s1"] ?? []).isEmpty })

    // Live polling appends encodeLatencyMs onto the active session sample series.
    let latestSample = model.samples["s1"]?.last
    #expect(latestSample?.encodeLatencyMs == 4.2)

    // Per-device recent sessions are fetched and cached by UUID.
    await model.loadRecentSessions(for: "u1")
    #expect(model.clientRecentSessions["u1"]?.count == 5)
    #expect(model.recentSessions(for: model.clients[0]).count == 5)

    // launch_error events surface a user-facing notice.
    model.handle(ServiceEvent(kind: .launchError, name: "Desktop"))
    #expect(model.notice == "Couldn't start Desktop.")
    model.handle(ServiceEvent(kind: .launchError, name: ""))
    #expect(model.notice == "Couldn't start the stream.")
  }

  @Test func streamTimerExpirationPairingClearAndOnboardingAutoPresent() async throws {
    let stub = ServiceStub.typical()
    stub.set("POST /api/clients/disconnect", #"{"status":true}"#)
    stub.set("/api/clients/list", #"{"named_certs":[]}"#)
    stub.set("/api/macos/permissions", #"{"status":true,"screen_recording":"denied","accessibility":"granted","system_audio":"system_managed","local_network":"granted"}"#)
    let suiteName = "io.github.Dey410.sunshine-enhanced.tests.\(UUID().uuidString)"
    let defaults = try #require(UserDefaults(suiteName: suiteName))
    defer { defaults.removePersistentDomain(forName: suiteName) }
    let model = AppModel(
      mode: .attached(endpoint),
      computerName: "Mac mini",
      makeClient: { _ in stub.client },
      readAddresses: { HostAddresses(lanIPv4: "10.0.0.2") },
      onboardingDefaults: defaults,
      autoPresentOnboardingEnabled: true
    )

    // Pairing clear hook fires when acknowledged or resolved.
    var cleared = 0
    model.onPairingCleared = { cleared += 1 }
    model.handle(ServiceEvent(kind: .pinRequired, name: ""))
    model.acknowledgePairingRequest()
    #expect(cleared == 1)

    // Onboarding auto-presents once when setup is incomplete, then stays dismissed.
    model.activate()
    #expect(await eventually { model.config != nil })
    model.maybeAutoPresentOnboarding()
    #expect(model.onboardingPresented)
    model.onboardingPresented = false
    model.markOnboardingSeen()
    model.maybeAutoPresentOnboarding()
    #expect(!model.onboardingPresented)

    // Stream timer fires notification callback on expiry (notify mode).
    var expiredEvents: [Bool] = []
    model.onStreamTimerExpired = { disconnected in expiredEvents.append(disconnected) }
    model.startStreamTimer(durationSeconds: 1, action: .notify)
    #expect(await eventually(.seconds(3)) { expiredEvents.count == 1 })
    #expect(expiredEvents == [false])
    #expect(model.streamTimerExpiredNotice)
    #expect(model.streamTimerAction == .notify)
  }

  @Test func liveScaleAdvancedVideoToolboxRestoreDesktopsAndHostInfoRefresh() async throws {
    let stub = ServiceStub.typical()
    stub.set("POST /api/clients/update", #"{"status":true}"#)
    stub.set("POST /api/apps", #"{"status":true}"#)
    stub.set("POST /api/apps/system/desktop/restore", #"{"status":true}"#)
    stub.set("PATCH /api/config", #"{"status":true,"appliedNow":true}"#)
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { model.config != nil && !model.streams.isEmpty })

    // Live scale updates the streaming device's per-client override via /api/clients/update.
    let stream = try #require(model.streams.first)
    #expect(model.currentLiveScale(for: stream) == 100)
    await model.setLiveScale(175, for: stream)
    let updateReq = try #require(stub.requests.last { $0.path == "/api/clients/update" })
    let updateJson = try #require(try JSONSerialization.jsonObject(with: updateReq.body) as? [String: Any])
    let overrides = try #require(updateJson["config_overrides"] as? [String: Any])
    #expect(overrides["dd_virtual_display_scale"] as? String == "175")

    // Advanced VideoToolbox setters update config cleanly.
    await model.setAv1Mode(2)
    await model.setVtCoder("cabac")
    await model.setVtSoftware("allowed")
    await model.setMinimumFpsTarget(30)
    #expect(model.config?.av1Mode == 2)
    #expect(model.config?.vtCoder == "cabac")
    #expect(model.config?.vtSoftware == "allowed")
    #expect(model.config?.minimumFpsTarget == 30)

    // Restore all 3 missing built-in Desktop entries.
    await model.restoreMissingBuiltInDesktops(auto: true, extend: true, replace: true)
    #expect(stub.count("/api/apps/system/desktop/restore") == 1)
    let appSaves = stub.requests.filter { $0.method == "POST" && $0.path == "/api/apps" }
    #expect(appSaves.count == 2)

    // Full refresh updates hostInfo when hardware/network interface changes.
    stub.set("/api/host/info", #"{"cpu_model":"Apple M4","gpu_model":"Apple M4","cpu_logical_cores":10,"ram_total_bytes":17179869184,"net_interface":"en5","net_link_speed_mbps":2500}"#)
    await model.refresh(full: true)
    #expect(model.hostInfo.netInterface == "en5")
    #expect(model.hostInfo.netLinkSpeedMbps == 2500)
  }
}
