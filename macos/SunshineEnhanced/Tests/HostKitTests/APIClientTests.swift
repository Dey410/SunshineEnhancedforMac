import Foundation
import HostKitTestSupport
import Security
import Testing

@testable import HostKit

@Suite struct APIClientTests {
  @Test func requestsCarryTheTokenAndAskForJSON() async throws {
    let seen = Seen()
    let client = StubProtocol.client { request, body in
      seen.record(request, body)
      return .init(body: #"{"activeSessions":1,"appRunning":true,"appName":"Desktop","paused":false}"#)
    }
    let status = try await client.sessionStatus()
    #expect(status == SessionStatus(activeSessions: 1, appRunning: true, appName: "Desktop", paused: false))
    #expect(seen.request?.url?.path == "/api/session/status")
    #expect(seen.request?.httpMethod == "GET")
    #expect(seen.request?.value(forHTTPHeaderField: "Authorization") == "Bearer tok")
    #expect(seen.request?.value(forHTTPHeaderField: "Accept") == "application/json")
  }

  @Test func historyPagesAskForWhatFollows() async throws {
    let seen = Seen()
    let client = StubProtocol.client { request, body in
      seen.record(request, body)
      return .init(body: #"{"sessions":[]}"#)
    }
    _ = try await client.recentSessions(limit: 50)
    #expect(seen.request?.url?.query() == "limit=50")
    _ = try await client.recentSessions(limit: 50, offset: 100, clientUUID: "u1")
    #expect(seen.request?.url?.query() == "limit=50&offset=100&client_uuid=u1")
  }

  @Test func updateStatusReportsAnUnavailableReleaseFeed() async throws {
    // A private repository answers 404: the service says so instead of reporting no newer release.
    let client = StubProtocol.client { request, _ in
      #expect(request.url?.path == "/api/updates/status")
      return .init(body: #"{"status":true,"current_version":"1.0.0","checking":false,"latest_release":null,"latest_prerelease":null,"last_check":"unavailable"}"#)
    }
    let update = try await client.updateStatus()
    #expect(update.lastCheck == .unavailable)
    #expect(update.latestRelease == nil)
  }

  @Test func updateStatusFromAnOlderServiceHasNoCheckResult() async throws {
    let client = StubProtocol.client { _, _ in
      .init(body: #"{"current_version":"1.0.0","checking":false,"last_check":"something-new"}"#)
    }
    #expect(try await client.updateStatus().lastCheck == nil)
    let older = StubProtocol.client { _, _ in .init(body: #"{"current_version":"1.0.0"}"#) }
    #expect(try await older.updateStatus().lastCheck == nil)
  }

  @Test func missingStatusFieldsHaveDefaults() async throws {
    let client = StubProtocol.client { _, _ in .init(body: "{}") }
    #expect(try await client.sessionStatus() == SessionStatus())
  }

  @Test func activeSessionsAreDecoded() async throws {
    let client = StubProtocol.client { request, _ in
      #expect(request.url?.path == "/api/history/sessions/active")
      return .init(body: """
        {"sessions":[{"uuid":"s1","protocol":"rtsp","client_name":"iPad","device_name":"iPad Pro","app_name":"Desktop",
        "width":2752,"height":2064,"target_fps":120,"codec":"HEVC","hdr":false,"uptime_seconds":61.5,
        "actual_fps":119.8,"actual_bitrate_kbps":48211.4,"encode_latency_ms":0}]}
        """)
    }
    let sessions = try await client.activeSessions()
    #expect(sessions == [ActiveSession(uuid: "s1", clientName: "iPad", appName: "Desktop", width: 2752, height: 2064,
                                       targetFps: 120, codec: "HEVC", uptimeSeconds: 61.5, actualFps: 119.8,
                                       actualBitrateKbps: 48211.4)])
    #expect(sessions.first?.id == "s1")
  }

  @Test func activeSessionWithOnlyAnIDIsDecoded() async throws {
    let client = StubProtocol.client { _, _ in .init(body: #"{"sessions":[{"uuid":"s2"}]}"#) }
    let session = try #require(try await client.activeSessions().first)
    #expect(session == ActiveSession(uuid: "s2", clientName: "", appName: "", width: 0, height: 0, targetFps: 0,
                                     codec: "", uptimeSeconds: 0, actualFps: 0, actualBitrateKbps: 0))
  }

  @Test func recentSessionsAskForALimitAndReadTimes() async throws {
    let seen = Seen()
    let client = StubProtocol.client { request, body in
      seen.record(request, body)
      return .init(body: """
        {"sessions":[
          {"uuid":"a","client_name":"iPad","app_name":"Desktop","width":1920,"height":1080,"target_fps":60,"codec":"H264",
           "start_time_unix":1764800000,"end_time_unix":1764803600,"duration_seconds":3600.0},
          {"uuid":"b","start_time_unix":1764810000,"end_time_unix":0,"duration_seconds":12.5},
          {"uuid":"c","start_time_unix":1764820000,"end_time_unix":null}
        ],"history_status":{}}
        """)
    }
    let sessions = try await client.recentSessions(limit: 5)
    #expect(seen.request?.url?.path == "/api/history/sessions")
    #expect(seen.request?.url?.query == "limit=5")
    #expect(sessions.map(\.id) == ["a", "b", "c"])
    #expect(sessions[0] == SessionSummary(uuid: "a", clientName: "iPad", appName: "Desktop", width: 1920, height: 1080,
                                          targetFps: 60, codec: "H264",
                                          startTime: Date(timeIntervalSince1970: 1_764_800_000),
                                          endTime: Date(timeIntervalSince1970: 1_764_803_600), durationSeconds: 3600))
    #expect(sessions[1].endTime == nil)
    #expect(sessions[1].durationSeconds == 12.5)
    #expect(sessions[2].endTime == nil)
    #expect(sessions[2].clientName == "")
  }

  @Test func pairedClientsAreDecoded() async throws {
    let client = StubProtocol.client { request, _ in
      #expect(request.url?.path == "/api/clients/list")
      return .init(body: """
        {"status":true,"named_certs":[
          {"name":"iPad","uuid":"u1","connected":true,"last_seen":1764800000,"perm":131071},
          {"name":"Mac","uuid":"u2","connected":false,"last_seen":0},
          {"uuid":"u3"}
        ]}
        """)
    }
    let clients = try await client.pairedClients()
    #expect(clients == [
      PairedClient(uuid: "u1", name: "iPad", connected: true, lastSeen: Date(timeIntervalSince1970: 1_764_800_000),
                   perm: 131_071),
      PairedClient(uuid: "u2", name: "Mac"),
      PairedClient(uuid: "u3", name: ""),
    ])
    #expect(clients.first?.id == "u1")
  }

  @Test func configIsReadLikeTheServiceReadsIt() async throws {
    let client = StubProtocol.client { request, _ in
      #expect(request.url?.path == "/api/config")
      return .init(body: #"{"status":true,"sunshine_name":"Studio","usb_wired_streaming_enabled":"enabled","stream_mic":"disabled","locale":"zh"}"#)
    }
    #expect(try await client.config() == ServiceConfig(hostName: "Studio", usbWiredStreaming: true,
                                                       streamMicrophone: false, locale: "zh"))
  }

  @Test func missingSettingsHaveTheServiceDefaults() async throws {
    let client = StubProtocol.client { _, _ in .init(body: #"{"status":true,"sunshine_name":""}"#) }
    #expect(try await client.config() == ServiceConfig())
  }

  @Test func booleansFollowTheService() {
    for value in ["true", "TRUE", "yes", "Yes", "enable", "enabled", "Enabled", "on", "ON", "1", "x1"] {
      #expect(ServiceConfig.isTrue(value))
    }
    for value in ["false", "FALSE", "disabled", "Disabled", "off", "0", ""] {
      #expect(!ServiceConfig.isTrue(value))
    }
    #expect(ServiceConfig.string(for: true) == "enabled")
    #expect(ServiceConfig.string(for: false) == "disabled")
  }

  @Test func setConfigPatchesAndReportsRestart() async throws {
    let seen = Seen()
    let client = StubProtocol.client { request, body in
      seen.record(request, body)
      return .init(body: #"{"status":true,"appliedNow":false,"deferred":false,"restartRequired":true}"#)
    }
    let change = try await client.setConfig([ServiceConfig.Key.usbWiredStreaming: "disabled"])
    #expect(change == ConfigChange(restartRequired: true))
    #expect(seen.request?.httpMethod == "PATCH")
    let json = try JSONSerialization.jsonObject(with: try #require(seen.body)) as? [String: String]
    #expect(json == ["usb_wired_streaming_enabled": "disabled"])
  }

  @Test func setConfigWithAnUnexpectedAnswerIsMalformed() async {
    let client = StubProtocol.client { _, _ in .init(body: "[]") }
    await #expect(throws: APIError.malformed) { try await client.setConfig(["stream_mic": "enabled"]) }
  }

  @Test func disconnectPostsTheDevice() async throws {
    let seen = Seen()
    let client = StubProtocol.client { request, body in
      seen.record(request, body)
      return .init(body: #"{"status":true}"#)
    }
    try await client.disconnect(clientUUID: "u1")
    #expect(seen.request?.url?.path == "/api/clients/disconnect")
    #expect(seen.request?.httpMethod == "POST")
    #expect(seen.request?.value(forHTTPHeaderField: "Content-Type") == "application/json")
    let json = try JSONSerialization.jsonObject(with: try #require(seen.body)) as? [String: String]
    #expect(json == ["uuid": "u1"])
  }

  @Test func httpErrorsAreReported() async {
    let client = StubProtocol.client { _, _ in .init(status: 401, body: #"{"error":"Unauthorized"}"#) }
    await #expect(throws: APIError.http(status: 401)) { try await client.sessionStatus() }
    await #expect(throws: APIError.http(status: 401)) { try await client.disconnect(clientUUID: "u1") }
  }

  @Test func unexpectedAnswersAreMalformed() async {
    let client = StubProtocol.client { _, _ in .init(body: "[1, 2]") }
    await #expect(throws: APIError.malformed) { try await client.activeSessions() }
    await #expect(throws: APIError.malformed) { try await client.config() }
  }

  @Test func loopbackEndpointUsesTheLocalAddress() {
    let endpoint = APIEndpoint.loopback(port: 47990, token: "t", certSHA256: "ABCDEF")
    #expect(endpoint.baseURL.absoluteString == "https://127.0.0.1:47990")
    #expect(endpoint.certSHA256 == "abcdef")
  }

  @Test func sessionDetailAndAppsAndPermissionsDecode() async throws {
    let client = StubProtocol.client { request, _ in
      switch request.url?.path {
      case "/api/history/sessions/s1":
        return .init(body: #"{"status":true,"samples":[{"timestamp_unix":1764800000,"actual_fps":119.5,"actual_bitrate_kbps":48000}]}"#)
      case "/api/apps":
        return .init(body: #"{"apps":[{"name":"Desktop","virtual-display-layout":"automatic"},{"name":"Desktop · Extend","virtual-display-layout":"extended"}]}"#)
      case "/api/macos/permissions":
        return .init(body: #"{"status":true,"screen_recording":"granted","accessibility":"denied","system_audio":"system_managed","local_network":"unknown"}"#)
      case "/api/logs":
        return .init(body: "[2026-12-05 10:00:00.000]: Info: Hello\n")
      default:
        return .init(status: 404, body: "{}")
      }
    }
    let detail = try await client.sessionDetail(uuid: "s1")
    #expect(detail.samples.count == 1)
    #expect(detail.samples[0].actualFps == 119.5)

    let apps = try await client.apps()
    #expect(apps.map(\.name) == ["Desktop", "Desktop · Extend"])
    #expect(apps[1].virtualDisplayLayout == "extended")

    let perms = try await client.macosPermissions()
    #expect(perms == MacOSPermissions(screenRecording: .granted, systemAudio: .systemManaged,
                                      accessibility: .denied, localNetwork: .unknown))

    let logText = try await client.logs(tail: 500)
    #expect(logText.contains("Hello"))
  }

  @Test func clientUpdatePreservesPassThroughFields() async throws {
    let seen = Seen()
    let client = StubProtocol.client { request, body in
      if request.url?.path == "/api/clients/list" {
        return .init(body: """
          {"status":true,"named_certs":[{
            "uuid":"u1","name":"iPad","connected":true,"perm":131071,
            "hdr_profile":"srgb","always_use_virtual_display":true,"allow_client_commands":true,
            "virtual_display_mode":2,"virtual_display_layout":"extended",
            "config_overrides":{"dd_virtual_display_scale":150,"custom_key":"keep"},
            "do":[{"cmd":"echo hi","elevated":false}]
          }]}
          """)
      }
      seen.record(request, body)
      return .init(body: #"{"status":true}"#)
    }
    var device = try #require(try await client.pairedClients().first)
    #expect(device.virtualDisplayScaleOverride == 150)
    device.name = "iPad Pro"
    device.virtualDisplayScaleOverride = 200
    let ok = try await client.updateClient(device)
    #expect(ok)
    #expect(seen.request?.url?.path == "/api/clients/update")
    let rawBody = try #require(seen.body)
    let payload = try #require(try JSONSerialization.jsonObject(with: rawBody) as? [String: Any])
    #expect(payload["name"] as? String == "iPad Pro")
    #expect(payload["hdr_profile"] as? String == "srgb")
    #expect(payload["always_use_virtual_display"] as? Bool == true)
    let overrides = try #require(payload["config_overrides"] as? [String: Any])
    #expect(overrides["dd_virtual_display_scale"] as? String == "200")
    #expect(overrides["custom_key"] as? String == "keep")
  }

  @Test func clientPermissionsBitmasksAndViewOnly() {
    #expect(ClientPermissions.all.contains(.touchAndPen))
    #expect(ClientPermissions.all.contains(.keyboardAndMouse))
    #expect(ClientPermissions.all.contains(.inputController))
    #expect(ClientPermissions.all.contains(.clipboard))
    #expect(ClientPermissions.all.contains(.launch))
    #expect(!ClientPermissions.all.isViewOnly)
    #expect(ClientPermissions.defaultNewClient.isViewOnly)
    var perms = ClientPermissions.defaultNewClient
    perms.insert(.touchAndPen)
    #expect(!perms.isViewOnly)
  }

  @Test func logParserParsesAndFoldsContinuations() {
    let raw = """
      [2026-12-05 20:15:30.123]: Info: Service ready
      [2026-12-05 20:15:31.456]: Warning: Packet loss detected
        details: retry=2
      [2026-12-05 20:15:32.789]: Error: Encoder reset
      """
    let entries = LogParser.parse(raw)
    #expect(entries.count == 3)
    #expect(entries[0].level == .info)
    #expect(entries[0].time == "20:15:30.123")
    #expect(entries[1].level == .warning)
    #expect(entries[1].message.contains("retry=2"))
    #expect(entries[2].level == .error)
  }

  @Test func audioDriversInspectDirectory() throws {
    let dir = FileManager.default.temporaryDirectory.appending(path: "hal-test-\(UUID().uuidString)")
    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    defer { try? FileManager.default.removeItem(at: dir) }

    #expect(AudioDriverStatus.current(in: dir) == AudioDriverStatus(virtualSpeakerInstalled: false, virtualMicrophoneInstalled: false))
    try FileManager.default.createDirectory(at: dir.appending(path: AudioDriverStatus.speakerDriverName), withIntermediateDirectories: true)
    #expect(AudioDriverStatus.current(in: dir) == AudioDriverStatus(virtualSpeakerInstalled: true, virtualMicrophoneInstalled: false))
    try FileManager.default.createDirectory(at: dir.appending(path: AudioDriverStatus.microphoneDriverName), withIntermediateDirectories: true)
    #expect(AudioDriverStatus.current(in: dir) == AudioDriverStatus(virtualSpeakerInstalled: true, virtualMicrophoneInstalled: true))

    // Bundled drivers with SunshineDynamicVisibility flag older installed drivers as needing update.
    let bundle = dir.appending(path: "App.app")
    let bundledHAL = bundle.appending(path: "Contents/Library/Audio/Plug-Ins/HAL")
    for name in [AudioDriverStatus.speakerDriverName, AudioDriverStatus.microphoneDriverName] {
      let contents = bundledHAL.appending(path: name).appending(path: "Contents")
      try FileManager.default.createDirectory(at: contents, withIntermediateDirectories: true)
      let plist: NSDictionary = [AudioDriverStatus.dynamicVisibilityPlistKey: true]
      #expect(plist.write(to: contents.appending(path: "Info.plist"), atomically: true))
    }
    #expect(AudioDriverStatus.current(in: dir, bundleURL: bundle) == AudioDriverStatus(
      virtualSpeakerInstalled: true, virtualMicrophoneInstalled: true, needsUpdate: true))

    // Once both installed drivers also advertise SunshineDynamicVisibility, needsUpdate clears.
    for name in [AudioDriverStatus.speakerDriverName, AudioDriverStatus.microphoneDriverName] {
      let contents = dir.appending(path: name).appending(path: "Contents")
      try FileManager.default.createDirectory(at: contents, withIntermediateDirectories: true)
      let plist: NSDictionary = [AudioDriverStatus.dynamicVisibilityPlistKey: true]
      #expect(plist.write(to: contents.appending(path: "Info.plist"), atomically: true))
    }
    #expect(AudioDriverStatus.current(in: dir, bundleURL: bundle) == AudioDriverStatus(
      virtualSpeakerInstalled: true, virtualMicrophoneInstalled: true, needsUpdate: false))
  }

  @Test func hostStatsOtpDisplayLayoutAndSessionDeleteWork() async throws {
    let seen = Seen()
    let client = StubProtocol.client { request, body in
      seen.record(request, body)
      switch (request.httpMethod ?? "GET", request.url?.path ?? "") {
      case ("GET", "/api/host/stats"):
        return .init(body: #"{"cpu_percent":22.5,"gpu_percent":48.0,"ram_percent":61.2}"#)
      case ("POST", "/api/otp"):
        return .init(body: #"{"status":true,"otp":"8421","ip":"192.168.1.20","name":"Studio"}"#)
      case ("GET", "/api/clients/display-layout"), ("PUT", "/api/clients/display-layout"):
        return .init(body: """
          {"status":true,"version":1,"nodes":[{"id":"1","label":"Built-in Display","kind":"physical","active":true,"primary":true}],
          "layout":{"version":1,"placements":{"u1":{"anchor_kind":"physical","anchor_id":"1","edge":"left","alignment":"center","gap_px":0}}}}
          """)
      case ("DELETE", "/api/history/sessions/h1"):
        return .init(body: #"{"status":"ok","uuid":"h1"}"#)
      case ("POST", "/api/apps/system/desktop/restore"):
        return .init(body: #"{"status":true}"#)
      default:
        return .init(status: 404, body: "{}")
      }
    }

    let stats = try await client.hostStats()
    #expect(stats == HostStats(cpuPercent: 22.5, gpuPercent: 48.0, ramPercent: 61.2))

    let otp = try await client.requestOTP(passphrase: "secret", deviceName: "iPad")
    #expect(otp == OTPResponse(otp: "8421", ip: "192.168.1.20", name: "Studio"))

    let snap = try await client.clientDisplayLayout()
    #expect(snap.primaryPhysicalNode?.id == "1")
    #expect(snap.layout.placements["u1"]?.edge == .left)

    let saved = try await client.saveClientDisplayLayout(snap.layout)
    #expect(saved.layout.placements["u1"]?.edge == .left)
    #expect(seen.request?.httpMethod == "PUT")

    try await client.deleteSession(uuid: "h1")
    #expect(seen.request?.httpMethod == "DELETE")

    try await client.restoreSystemDesktopApp()
    #expect(seen.request?.url?.path == "/api/apps/system/desktop/restore")
  }

  @Test func appsCrudLiveStreamControlsAndUpdateStatusWork() async throws {
    let seen = Seen()
    let client = StubProtocol.client { request, body in
      seen.record(request, body)
      switch (request.httpMethod ?? "GET", request.url?.path ?? "") {
      case ("GET", "/api/host/info"):
        return .init(body: #"{"cpu_model":"Apple M4","gpu_model":"Apple M4","cpu_logical_cores":10,"ram_total_bytes":17179869184,"net_interface":"en0","net_link_speed_mbps":1000}"#)
      case ("POST", "/api/apps"):
        return .init(body: #"{"status":true}"#)
      case ("POST", "/api/apps/delete"):
        return .init(body: #"{"status":true}"#)
      case ("POST", "/api/apps/reorder"):
        return .init(body: #"{"status":true}"#)
      case ("POST", "/api/clients/unpair-all"):
        return .init(body: #"{"status":true}"#)
      case ("POST", "/api/session/bitrate"):
        return .init(body: #"{"status":true,"sessions_updated":1,"applied_kbps":65000}"#)
      case ("POST", "/api/session/idr"):
        return .init(body: #"{"status":true}"#)
      case ("GET", "/api/updates/status"):
        return .init(body: #"{"status":true,"current_version":"2.24.0","checking":false,"latest_release":{"version":"2.25.0","name":"v2.25.0","url":"https://example.com/rel","body":"Notes","published_at":"2026-12-06","is_prerelease":false}}"#)
      default:
        return .init(status: 404, body: "{}")
      }
    }

    let info = try await client.hostInfo()
    #expect(info.cpuModel == "Apple M4" && info.netLinkSpeedMbps == 1000)

    let entry = AppEntry(uuid: "app-1", name: "Safari", detached: [#"open -a "/Applications/Safari.app""#],
                         virtualDisplayLayout: "extended")
    #expect(try await client.saveApp(entry, index: 1))
    #expect(try await client.deleteApp(uuid: "app-1", index: 1))
    #expect(try await client.reorderApps(uuids: ["app-1", "app-2"]))
    #expect(try await client.unpairAllClients())

    let bitrate = try await client.setLiveBitrate(kbps: 65_000, clientUUID: "u1")
    #expect(bitrate.sessionsUpdated == 1 && bitrate.appliedKbps == 65_000)

    try await client.requestKeyframe()
    #expect(seen.request?.url?.path == "/api/session/idr")

    let update = try await client.updateStatus(force: true)
    #expect(update.currentVersion == "2.24.0" && update.latestRelease?.version == "2.25.0")
  }

  @Test func logDiagnosticsAndMacAppScannerWork() throws {
    let entries = LogParser.parse("""
      [2026-12-05 20:00:00.000]: Info: Sunshine started
      [2026-12-05 20:00:01.000]: Error: VideoToolbox encoder probe failed
      [2026-12-05 20:00:02.000]: Warning: Screen Recording permission denied
      [2026-12-05 20:00:03.000]: Error: Failed to bind socket: Address already in use
      [2026-12-05 20:00:04.000]: Warning: Repeated packet loss detected
      """)
    let findings = LogDiagnostics.analyze(entries)
    let kinds = Set(findings.map(\.kind))
    #expect(kinds.contains(.encoderFailure))
    #expect(kinds.contains(.permissionDenied))
    #expect(kinds.contains(.portBind))
    #expect(kinds.contains(.networkLoss))

    let dir = FileManager.default.temporaryDirectory.appending(path: "scan-apps-\(UUID().uuidString)")
    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    defer { try? FileManager.default.removeItem(at: dir) }
    try FileManager.default.createDirectory(at: dir.appending(path: "SampleTool.app"), withIntermediateDirectories: true)
    try FileManager.default.createDirectory(at: dir.appending(path: "Sunshine Enhanced for Mac.app"), withIntermediateDirectories: true)

    let found = MacAppScanner.scan(directories: [dir])
    #expect(found.map(\.name) == ["SampleTool"])
    #expect(found[0].launchCommand.contains("SampleTool.app"))
  }

  @Test func sessionMetadataMicActivePairedAtAndClientUuidFilterDecode() async throws {
    let seen = Seen()
    let client = StubProtocol.client { request, body in
      seen.record(request, body)
      switch request.url?.path ?? "" {
      case "/api/history/sessions/active":
        return .init(body: """
          {"sessions":[{"uuid":"s9","client_uuid":"u1","client_name":"iPad Pro","app_name":"Desktop",
          "width":2752,"height":2064,"target_fps":120,"codec":"HEVC","uptime_seconds":90,
          "actual_fps":119.5,"actual_bitrate_kbps":45000,"encode_latency_ms":4.3,
          "connection_path":"usb","layout":"extended","display_scale":200,
          "client_address":"169.254.1.2","mic_active":true}]}
          """)
      case "/api/history/sessions":
        return .init(body: """
          {"sessions":[{"uuid":"h9","client_uuid":"u1","client_name":"iPad Pro","app_name":"Desktop",
          "width":2752,"height":2064,"target_fps":120,"codec":"HEVC","verdict":"healthy",
          "connection_path":"neighbor","layout":"exclusive","display_scale":175,
          "client_address":"192.168.1.40","start_time_unix":1764800000,"end_time_unix":1764803600,
          "duration_seconds":3600}]}
          """)
      case "/api/clients/list":
        return .init(body: """
          {"status":true,"named_certs":[
            {"uuid":"u1","name":"iPad Pro","connected":true,"last_seen":1764800000,"paired_at":1764700000},
            {"uuid":"u2","name":"Old iPad","connected":false,"paired_at":0}
          ]}
          """)
      default:
        return .init(status: 404, body: "{}")
      }
    }

    let active = try #require(try await client.activeSessions().first)
    #expect(active.clientUuid == "u1")
    #expect(active.connectionPath == "usb")
    #expect(active.layout == "extended")
    #expect(active.displayScale == 200)
    #expect(active.clientAddress == "169.254.1.2")
    #expect(active.micActive)
    #expect(active.encodeLatencyMs == 4.3)

    let filtered = try await client.recentSessions(limit: 5, clientUUID: "u1")
    #expect(seen.request?.url?.query == "limit=5&client_uuid=u1")
    let summary = try #require(filtered.first)
    #expect(summary.clientUuid == "u1")
    #expect(summary.connectionPath == "neighbor")
    #expect(summary.layout == "exclusive")
    #expect(summary.displayScale == 175)
    #expect(summary.clientAddress == "192.168.1.40")

    let clients = try await client.pairedClients()
    #expect(clients[0].pairedAt == Date(timeIntervalSince1970: 1_764_700_000))
    #expect(clients[1].pairedAt == nil)
  }

  @Test func appEntryPreservesUnknownFieldsAndMultiplePrepCommands() throws {
    let json = Data("""
      {
        "uuid": "app-custom",
        "name": "Blender",
        "detached": ["open -a Blender", "echo started"],
        "prep-cmd": [
          {"do": "echo pre1", "undo": "echo post1"},
          {"do": "echo pre2", "undo": "echo post2"}
        ],
        "config-overrides": {"hevc_mode": 2, "max_bitrate": 50000},
        "state-cmd": [{"do": "echo state"}],
        "custom-flag": true
      }
      """.utf8)
    var entry = try APIDecoding.decoder.decode(AppEntry.self, from: json)
    #expect(entry.prepCmds.count == 2)
    #expect(entry.detached == ["open -a Blender", "echo started"])
    #expect(entry.extraFields["custom-flag"] == .bool(true))

    entry.name = "Blender 4"
    entry.prepCmds.append(AppPrepCommand(doCmd: "echo pre3", undoCmd: "echo post3"))
    let payload = entry.savePayload(index: 2)
    #expect(payload["index"] as? Int == 2)
    #expect(payload["name"] as? String == "Blender 4")
    #expect(payload["custom-flag"] as? Bool == true)
    let overrides = try #require(payload["config-overrides"] as? [String: Any])
    #expect((overrides["hevc_mode"] as? Int64) == 2 || (overrides["hevc_mode"] as? Int) == 2)
    let stateCmd = try #require(payload["state-cmd"] as? [[String: Any]])
    #expect(stateCmd.first?["do"] as? String == "echo state")
    let prep = try #require(payload["prep-cmd"] as? [[String: String]])
    #expect(prep.count == 3)
    #expect(prep[2] == ["do": "echo pre3", "undo": "echo post3"])
  }

  @Test func serviceConfigDefaultsAndAdvancedVideoToolboxKeys() {
    let defaults = ServiceConfig()
    #expect(defaults.virtualDisplayScale == 0)
    #expect(defaults.lidCloseEndsStreams == true)
    #expect(defaults.displayOffOnClientDisconnect == false)
    #expect(defaults.hostAdaptivePacing == false)
    #expect(defaults.av1Mode == 0)
    #expect(defaults.vtCoder == "auto")
    #expect(defaults.vtSoftware == "auto")
    #expect(defaults.minimumFpsTarget == 20)

    let parsed = ServiceConfig(values: [
      "av1_mode": "3",
      "vt_coder": "CABAC",
      "vt_software": "Allowed",
      "minimum_fps_target": "30",
      "lid_close_ends_streams": "FALSE",
      "display_off_on_client_disconnect": "enabled",
      "host_adaptive_pacing": "TRUE",
      "dd_virtual_display_scale": "-1",
    ])
    #expect(parsed.av1Mode == 3)
    #expect(parsed.vtCoder == "cabac")
    #expect(parsed.vtSoftware == "allowed")
    #expect(parsed.minimumFpsTarget == 30)
    #expect(parsed.lidCloseEndsStreams == false)
    #expect(parsed.displayOffOnClientDisconnect == true)
    #expect(parsed.hostAdaptivePacing == true)
    #expect(parsed.virtualDisplayScale == -1)
  }

  @Test func touchHelperStatusVersionComparisonAndDiagnosticsRemediation() throws {
    let root = FileManager.default.temporaryDirectory.appending(path: "touch-helper-test-\(UUID().uuidString)")
    let appBundle = root.appending(path: "Host.app")
    let contents = appBundle.appending(path: "Contents")
    try FileManager.default.createDirectory(at: contents, withIntermediateDirectories: true)
    defer { try? FileManager.default.removeItem(at: root) }
    let plist: NSDictionary = [
      "CFBundleIdentifier": "io.github.Dey410.sunshine-enhanced.test",
      "CFBundleName": "Host",
      "CFBundleVersion": "1",
    ]
    #expect(plist.write(to: contents.appending(path: "Info.plist"), atomically: true))
    let bundle = try #require(Bundle(url: appBundle))

    // Missing helper bundle
    #expect(TouchHelperStatus.current(bundle: bundle, osMajor: 27).state == .missingBundle)

    // Present helper bundle
    let helper = contents.appending(path: "Helpers/SunshineEnhancedTouch.app")
    try FileManager.default.createDirectory(at: helper, withIntermediateDirectories: true)
    #expect(TouchHelperStatus.current(bundle: bundle, osMajor: 26).state == .unsupportedOS)
    #expect(TouchHelperStatus.current(bundle: bundle, osMajor: 27).state == .missingEntitlement)
    #expect(TouchHelperStatus.current(bundle: bundle, osMajor: 27, hasEntitlement: { _ in true }).state == .ready)
    #expect(TouchHelperStatus.current(bundle: bundle, osMajor: 27, hasEntitlement: { _ in true }).isActive)

    // Semantic version comparison
    #expect(VersionComparison.isNewer("2.25.0", than: "2.24.0"))
    #expect(VersionComparison.isNewer("v2.10.0", than: "v2.9.0"))
    #expect(VersionComparison.isNewer("2.24.0", than: "2.24.0-rc.1"))
    #expect(!VersionComparison.isNewer("2.24.0-rc.1", than: "2.24.0"))
    #expect(!VersionComparison.isNewer("2.24.0", than: "2.24.0"))
    #expect(!VersionComparison.isNewer("0.0.0-fake", than: "2.24.0"))
    #expect(VersionComparison.isNewer("2.24.1+build7", than: "2.24.0"))

    // Diagnostics remediation & Local Network rule
    let entries = LogParser.parse("""
      [2026-12-05 20:00:01.000]: Error: VideoToolbox encoder probe failed
      [2026-12-05 20:00:02.000]: Warning: Local Network permission denied for Bonjour broadcast
      """)
    let findings = LogDiagnostics.analyze(entries)
    let encoder = try #require(findings.first { $0.kind == .encoderFailure })
    #expect(encoder.remediation == .openDisplay)
    let perm = try #require(findings.first { $0.kind == .permissionDenied })
    #expect(perm.remediation == .openPrivacy)
  }
}

/// The certificate the C++ tests use, so both sides agree on the fingerprint.
private let testCertificateBase64 = """
  MIIBbDCCARKgAwIBAgIUMiLSA9eQHXQzWo1guz5vvTBAcmMwCgYIKoZIzj0EAwIw\
  GzEZMBcGA1UEAwwQbmF0aXZlLWhvc3QtdGVzdDAgFw0yNjEyMDQxMTQyMDNaGA8y\
  MTI2MTExMDExNDIwM1owGzEZMBcGA1UEAwwQbmF0aXZlLWhvc3QtdGVzdDBZMBMG\
  ByqGSM49AgEGCCqGSM49AwEHA0IABNYlC1w9JqOoiqAQzqeRsm7pdTssZvvfh7Di\
  09t0I7kpwXV/BgujlYqA2H/mLl4er8U9cn6mfS060Tp2UM5VKgKjMjAwMB0GA1Ud\
  DgQWBBRKr787uCD7aQFBzywjSiZKYPkjnzAPBgNVHRMBAf8EBTADAQH/MAoGCCqG\
  SM49BAMCA0gAMEUCIHEtt9kaH2vOoukCtQPjk8CtwQFJ9ftMPm8QiIMQY0jtAiEA\
  1WgrRNvgqv1J7lV5R7G6/G22lAEbVZVWqkPiwz9fYaI=
  """
private let testCertificateSHA256 = "a0c40da354d5d02981377eaf1a4e6aadc531b088abfcde25a1a0b6620c6ddfef"

@Suite struct CertificatePinningTests {
  private func trust() throws -> SecTrust {
    let der = try #require(Data(base64Encoded: testCertificateBase64))
    let certificate = try #require(SecCertificateCreateWithData(nil, der as CFData))
    var trust: SecTrust?
    #expect(SecTrustCreateWithCertificates(certificate, SecPolicyCreateBasicX509(), &trust) == errSecSuccess)
    return try #require(trust)
  }

  @Test func fingerprintMatchesTheService() throws {
    let der = try #require(Data(base64Encoded: testCertificateBase64))
    let certificate = try #require(SecCertificateCreateWithData(nil, der as CFData))
    #expect(APIClient.fingerprint(of: certificate) == testCertificateSHA256)
  }

  @Test func onlyTheReportedCertificateIsTrusted() throws {
    let trust = try trust()
    #expect(APIClient.leafMatches(trust, certSHA256: testCertificateSHA256))
    #expect(APIClient.leafMatches(trust, certSHA256: testCertificateSHA256.uppercased()))
    #expect(!APIClient.leafMatches(trust, certSHA256: String(repeating: "0", count: 64)))
    #expect(!APIClient.leafMatches(trust, certSHA256: ""))
  }

  @Test func sha256OfKnownBytes() {
    #expect(APIClient.sha256Hex(Data("abc".utf8)) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
  }
}
