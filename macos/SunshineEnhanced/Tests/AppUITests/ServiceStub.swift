import Foundation
import HostKit
import HostKitTestSupport

/// A fake service API: answers each path with a set reply and records what was asked.
final class ServiceStub: @unchecked Sendable {
  struct Request {
    var method: String
    var path: String
    var query: String?
    var body: Data
  }

  private let lock = NSLock()
  private var replies: [String: StubProtocol.Reply] = [:]
  private var recorded: [Request] = []

  /// A client whose requests this stub answers.
  private(set) lazy var client: APIClient = StubProtocol.client { [weak self] request, body in
    self?.answer(request, body) ?? .init(status: 503, body: "{}")
  }

  /// Answer a path, or "METHOD path", with a reply.
  func set(_ route: String, status: Int = 200, _ body: String) {
    lock.withLock { replies[route] = .init(status: status, body: body) }
  }

  /// Answer a path with something that isn't text.
  func set(_ route: String, data: Data) {
    lock.withLock { replies[route] = .init(data: data) }
  }

  /// Everything asked so far.
  var requests: [Request] { lock.withLock { recorded } }

  /// How often a path was asked for.
  func count(_ path: String) -> Int {
    requests.filter { $0.path == path }.count
  }

  private func answer(_ request: URLRequest, _ body: Data) -> StubProtocol.Reply {
    let method = request.httpMethod ?? "GET"
    let path = request.url?.path ?? ""
    return lock.withLock {
      recorded.append(Request(method: method, path: path, query: request.url?.query(), body: body))
      return replies["\(method) \(path)"] ?? replies[path] ?? .init(status: 404, body: "{}")
    }
  }

  /// A stub with a typical service: one stream from an iPad, history, two devices and settings.
  static func typical() -> ServiceStub {
    let stub = ServiceStub()
    stub.set("/api/session/status", #"{"status":true,"activeSessions":1,"appRunning":true,"paused":false,"appName":"Desktop"}"#)
    stub.set("/api/host/stats", #"{"cpu_percent":18.4,"gpu_percent":42.1,"ram_percent":55.0}"#)
    stub.set("/api/host/info", #"{"cpu_model":"Apple M4","gpu_model":"Apple M4","cpu_logical_cores":10,"ram_total_bytes":17179869184,"net_interface":"en0","net_link_speed_mbps":1000}"#)
    stub.set("POST /api/session/bitrate", #"{"status":true,"sessions_updated":1,"applied_kbps":60000}"#)
    stub.set("POST /api/session/idr", #"{"status":true}"#)
    stub.set("/api/updates/status", #"{"status":true,"current_version":"2.24.0","checking":false}"#)
    stub.set("/api/history/sessions/active", """
      {"sessions":[{"uuid":"s1","client_name":"iPad","app_name":"Desktop","width":2752,"height":2064,
      "target_fps":120,"codec":"HEVC","uptime_seconds":2520,"actual_fps":119.6,"actual_bitrate_kbps":48211,
      "encode_latency_ms":4.2,"frame_interval_jitter_ms":1.5,"client_reported_losses":0,
      "connection_path":"usb","layout":"extended","display_scale":200,"client_address":"169.254.1.2","mic_active":true}]}
      """)
    let nowUnix = Int(Date().timeIntervalSince1970)
    let sampleList = (0..<12).map { i in
      #"{"timestamp_unix":\#(nowUnix - (11 - i) * 2),"actual_fps":\#(118.5 + Double(i % 3) * 0.5),"actual_bitrate_kbps":\#(45000 + (i % 4) * 1200),"encode_latency_ms":\#(3.6 + Double(i % 4) * 0.4),"frame_interval_jitter_ms":1.4,"client_reported_losses":0,"host_cpu_percent":18.0,"host_gpu_percent":41.0}"#
    }.joined(separator: ",")
    stub.set("/api/history/sessions/s1", #"{"status":true,"uuid":"s1","client_name":"iPad","app_name":"Desktop","width":2752,"height":2064,"target_fps":120,"codec":"HEVC","verdict":"healthy","connection_path":"usb","layout":"extended","display_scale":200,"client_address":"169.254.1.2","samples":[\#(sampleList)]}"#)
    stub.set("/api/history/sessions/h1", #"{"status":true,"uuid":"h1","client_uuid":"u1","client_name":"iPad","app_name":"Desktop","width":2752,"height":2064,"target_fps":120,"codec":"HEVC","verdict":"degraded","connection_path":"neighbor","layout":"extended","display_scale":200,"client_address":"192.168.1.40","start_time_unix":1764792800,"end_time_unix":1764796400,"duration_seconds":3600,"samples":[\#(sampleList)]}"#)
    let ended = (1...6).map { index in
      #"{"uuid":"h\#(index)","client_uuid":"u1","client_name":"iPad","app_name":"Desktop","width":2752,"height":2064,"target_fps":120,"codec":"HEVC","verdict":"\#(index == 2 ? "degraded" : "healthy")","connection_path":"neighbor","layout":"extended","display_scale":200,"client_address":"192.168.1.40","start_time_unix":\#(1_764_800_000 - index * 7200),"end_time_unix":\#(1_764_803_600 - index * 7200),"duration_seconds":3600}"#
    }
    stub.set("/api/history/sessions", """
      {"sessions":[{"uuid":"s1","client_name":"iPad","start_time_unix":1764810000,"end_time_unix":null},\(ended.joined(separator: ","))]}
      """)
    stub.set("/api/clients/list", """
      {"named_certs":[{"name":"iPad","uuid":"u1","connected":true,"paired_at":1764700000,"perm":119480064,"enabled":true,"allow_sleep":true},{"name":"Mac","uuid":"u2","connected":false,"perm":119480064,"enabled":true,"allow_sleep":false}]}
      """)
    stub.set("/api/clients/display-layout", """
      {"status":true,"version":1,"nodes":[{"id":"1","label":"Built-in Display","kind":"physical","active":true,"primary":true}],
      "layout":{"version":1,"placements":{"u1":{"anchor_kind":"physical","anchor_id":"1","edge":"right","alignment":"center","gap_px":0}}}}
      """)
    stub.set("/api/apps", """
      {"apps":[{"name":"Desktop","virtual-display-layout":"automatic"},{"name":"Desktop · Extend","virtual-display-layout":"extended"},{"name":"Desktop · Replace","virtual-display-layout":"exclusive"}]}
      """)
    stub.set("/api/macos/permissions", #"{"status":true,"screen_recording":"granted","accessibility":"granted","system_audio":"system_managed","local_network":"granted"}"#)
    stub.set("/api/logs", """
      [2026-12-05 20:00:00.123]: Info: Sunshine Enhanced started
      [2026-12-05 20:00:02.456]: Warning: Sample warning entry
      [2026-12-05 20:00:04.789]: Error: Sample error entry
      """)
    stub.set("/api/config", #"{"status":true,"sunshine_name":"Studio","usb_wired_streaming_enabled":"enabled"}"#)
    return stub
  }
}

/// Waits until a condition holds, checking every few milliseconds.
@MainActor
func eventually(_ timeout: Duration = .seconds(5), _ condition: @MainActor () -> Bool) async -> Bool {
  let deadline = ContinuousClock.now + timeout
  while ContinuousClock.now < deadline {
    if condition() {
      return true
    }
    try? await Task.sleep(for: .milliseconds(10))
  }
  return condition()
}
