import Foundation

/// GET /api/session/status.
public struct SessionStatus: Decodable, Equatable, Sendable {
  /// Streams in progress.
  public var activeSessions: Int
  /// Whether an app (a 「桌面」) is running, streamed or not.
  public var appRunning: Bool
  /// The running app's name, or empty.
  public var appName: String
  /// Whether the app runs with no stream: the client paused.
  public var paused: Bool

  public init(activeSessions: Int = 0, appRunning: Bool = false, appName: String = "", paused: Bool = false) {
    self.activeSessions = activeSessions
    self.appRunning = appRunning
    self.appName = appName
    self.paused = paused
  }

  public init(from decoder: any Decoder) throws {
    let container = try decoder.container(keyedBy: CodingKeys.self)
    activeSessions = try container.decodeIfPresent(Int.self, forKey: .activeSessions) ?? 0
    appRunning = try container.decodeIfPresent(Bool.self, forKey: .appRunning) ?? false
    appName = try container.decodeIfPresent(String.self, forKey: .appName) ?? ""
    paused = try container.decodeIfPresent(Bool.self, forKey: .paused) ?? false
  }

  enum CodingKeys: String, CodingKey {
    case activeSessions, appRunning, appName, paused
  }
}

/// A stream in progress, from GET /api/history/sessions/active.
public struct ActiveSession: Decodable, Equatable, Sendable, Identifiable {
  public var uuid: String
  public var clientName: String
  public var appName: String
  public var width: Int
  public var height: Int
  public var targetFps: Int
  public var codec: String
  public var hdr: Bool
  public var yuv444: Bool
  public var uptimeSeconds: Double
  /// Frames per second over the last sample.
  public var actualFps: Double
  /// Kilobits per second over the last sample.
  public var actualBitrateKbps: Double
  /// Current encoder target bitrate in kbps.
  public var encoderBitrateKbps: Int
  /// Client requested bitrate in kbps.
  public var requestedBitrateKbps: Int
  /// Last frame encode latency in ms.
  public var encodeLatencyMs: Double
  public var frameIntervalJitterMs: Double
  public var clientReportedLosses: Int
  public var idrRequests: Int
  /// Lost frames the device worked around without asking for a whole new picture.
  public var refInvalidations: Int
  public var bytesSent: Int64
  /// Paired client UUID for this active session, if known.
  public var clientUuid: String
  /// Network path classification (`"usb"`, `"this_mac"`, `"neighbor"`, `"router"`, `"beyond_network"`, or `""`).
  public var connectionPath: String
  /// Resolved virtual display layout (`"extended"`, `"exclusive"`, `"physical"`, or `""`).
  public var layout: String
  /// Effective virtual display scale percent (e.g. 200), or 0 if not using a scaled virtual display.
  public var displayScale: Int
  /// Peer IP address reported for the stream.
  public var clientAddress: String
  /// Whether a microphone audio packet from the client was decoded recently.
  public var micActive: Bool

  public var id: String { uuid }

  public init(uuid: String, clientName: String, appName: String, width: Int, height: Int, targetFps: Int,
              codec: String, hdr: Bool = false, yuv444: Bool = false, uptimeSeconds: Double, actualFps: Double,
              actualBitrateKbps: Double, encoderBitrateKbps: Int = 0, requestedBitrateKbps: Int = 0,
              encodeLatencyMs: Double = 0, frameIntervalJitterMs: Double = 0, clientReportedLosses: Int = 0,
              idrRequests: Int = 0, refInvalidations: Int = 0, bytesSent: Int64 = 0, clientUuid: String = "", connectionPath: String = "",
              layout: String = "", displayScale: Int = 0, clientAddress: String = "", micActive: Bool = false) {
    self.uuid = uuid
    self.clientName = clientName
    self.appName = appName
    self.width = width
    self.height = height
    self.targetFps = targetFps
    self.codec = codec
    self.hdr = hdr
    self.yuv444 = yuv444
    self.uptimeSeconds = uptimeSeconds
    self.actualFps = actualFps
    self.actualBitrateKbps = actualBitrateKbps
    self.encoderBitrateKbps = encoderBitrateKbps
    self.requestedBitrateKbps = requestedBitrateKbps
    self.encodeLatencyMs = encodeLatencyMs
    self.frameIntervalJitterMs = frameIntervalJitterMs
    self.clientReportedLosses = clientReportedLosses
    self.idrRequests = idrRequests
    self.refInvalidations = refInvalidations
    self.bytesSent = bytesSent
    self.clientUuid = clientUuid
    self.connectionPath = connectionPath
    self.layout = layout
    self.displayScale = displayScale
    self.clientAddress = clientAddress
    self.micActive = micActive
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    uuid = try c.decode(String.self, forKey: .uuid)
    clientName = try c.decodeIfPresent(String.self, forKey: .clientName) ?? ""
    appName = try c.decodeIfPresent(String.self, forKey: .appName) ?? ""
    width = try c.decodeIfPresent(Int.self, forKey: .width) ?? 0
    height = try c.decodeIfPresent(Int.self, forKey: .height) ?? 0
    targetFps = try c.decodeIfPresent(Int.self, forKey: .targetFps) ?? 0
    codec = try c.decodeIfPresent(String.self, forKey: .codec) ?? ""
    hdr = try c.decodeIfPresent(Bool.self, forKey: .hdr) ?? false
    yuv444 = try c.decodeIfPresent(Bool.self, forKey: .yuv444) ?? false
    uptimeSeconds = try c.decodeIfPresent(Double.self, forKey: .uptimeSeconds) ?? 0
    actualFps = try c.decodeIfPresent(Double.self, forKey: .actualFps) ?? 0
    actualBitrateKbps = try c.decodeIfPresent(Double.self, forKey: .actualBitrateKbps) ?? 0
    encoderBitrateKbps = try c.decodeIfPresent(Int.self, forKey: .encoderBitrateKbps) ?? 0
    requestedBitrateKbps = try c.decodeIfPresent(Int.self, forKey: .requestedBitrateKbps) ?? 0
    encodeLatencyMs = try c.decodeIfPresent(Double.self, forKey: .encodeLatencyMs) ?? 0
    frameIntervalJitterMs = try c.decodeIfPresent(Double.self, forKey: .frameIntervalJitterMs) ?? 0
    clientReportedLosses = try c.decodeIfPresent(Int.self, forKey: .clientReportedLosses) ?? 0
    idrRequests = try c.decodeIfPresent(Int.self, forKey: .idrRequests) ?? 0
    refInvalidations = try c.decodeIfPresent(Int.self, forKey: .refInvalidations) ?? 0
    bytesSent = try c.decodeIfPresent(Int64.self, forKey: .bytesSent) ?? 0
    clientUuid = try c.decodeIfPresent(String.self, forKey: .clientUuid) ?? ""
    connectionPath = try c.decodeIfPresent(String.self, forKey: .connectionPath) ?? ""
    layout = try c.decodeIfPresent(String.self, forKey: .layout) ?? ""
    displayScale = try c.decodeIfPresent(Int.self, forKey: .displayScale) ?? 0
    clientAddress = try c.decodeIfPresent(String.self, forKey: .clientAddress) ?? ""
    micActive = try c.decodeIfPresent(Bool.self, forKey: .micActive) ?? false
  }

  enum CodingKeys: String, CodingKey {
    case uuid, clientName, appName, width, height, targetFps, codec, hdr, yuv444, uptimeSeconds
    case actualFps, actualBitrateKbps, encoderBitrateKbps, requestedBitrateKbps, encodeLatencyMs
    case frameIntervalJitterMs, clientReportedLosses, idrRequests, refInvalidations, bytesSent
    case clientUuid, connectionPath, layout, displayScale, clientAddress, micActive
  }
}

/// One telemetry sample from GET /api/history/sessions/<uuid> or live polling.
public struct SessionSample: Decodable, Equatable, Sendable, Identifiable {
  public var timestamp: Date
  public var actualFps: Double
  public var actualBitrateKbps: Double
  public var encodeLatencyMs: Double
  public var frameIntervalJitterMs: Double
  public var videoDropped: Int
  public var clientReportedLosses: Int
  public var idrRequests: Int
  /// Lost frames the device worked around without asking for a whole new picture.
  public var refInvalidations: Int
  public var hostCpuPercent: Double
  public var hostGpuPercent: Double

  public var id: TimeInterval { timestamp.timeIntervalSince1970 }

  /// How often the picture was interrupted since the stream began. A lost frame is both reported
  /// and asked about, but a device can't report one it got no packet of, so the larger number counts.
  public var interruptions: Int { max(clientReportedLosses, idrRequests + refInvalidations) }

  public init(timestamp: Date, actualFps: Double, actualBitrateKbps: Double, encodeLatencyMs: Double = 0,
              frameIntervalJitterMs: Double = 0, videoDropped: Int = 0, clientReportedLosses: Int = 0,
              idrRequests: Int = 0, refInvalidations: Int = 0, hostCpuPercent: Double = -1, hostGpuPercent: Double = -1) {
    self.timestamp = timestamp
    self.actualFps = actualFps
    self.actualBitrateKbps = actualBitrateKbps
    self.encodeLatencyMs = encodeLatencyMs
    self.frameIntervalJitterMs = frameIntervalJitterMs
    self.videoDropped = videoDropped
    self.clientReportedLosses = clientReportedLosses
    self.idrRequests = idrRequests
    self.refInvalidations = refInvalidations
    self.hostCpuPercent = hostCpuPercent
    self.hostGpuPercent = hostGpuPercent
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    let unix = try c.decodeIfPresent(Double.self, forKey: .timestampUnix) ?? 0
    timestamp = Date(timeIntervalSince1970: unix)
    actualFps = try c.decodeIfPresent(Double.self, forKey: .actualFps) ?? 0
    actualBitrateKbps = try c.decodeIfPresent(Double.self, forKey: .actualBitrateKbps) ?? 0
    encodeLatencyMs = try c.decodeIfPresent(Double.self, forKey: .encodeLatencyMs) ?? 0
    frameIntervalJitterMs = try c.decodeIfPresent(Double.self, forKey: .frameIntervalJitterMs) ?? 0
    videoDropped = try c.decodeIfPresent(Int.self, forKey: .videoDropped) ?? 0
    clientReportedLosses = try c.decodeIfPresent(Int.self, forKey: .clientReportedLosses) ?? 0
    idrRequests = try c.decodeIfPresent(Int.self, forKey: .idrRequests) ?? 0
    refInvalidations = try c.decodeIfPresent(Int.self, forKey: .refInvalidations) ?? 0
    hostCpuPercent = try c.decodeIfPresent(Double.self, forKey: .hostCpuPercent) ?? -1
    hostGpuPercent = try c.decodeIfPresent(Double.self, forKey: .hostGpuPercent) ?? -1
  }

  enum CodingKeys: String, CodingKey {
    case timestampUnix, actualFps, actualBitrateKbps, encodeLatencyMs
    case frameIntervalJitterMs, videoDropped, clientReportedLosses, idrRequests, refInvalidations
    case hostCpuPercent, hostGpuPercent
  }
}

/// Detail response from GET /api/history/sessions/<uuid>.
public struct SessionDetail: Decodable, Equatable, Sendable {
  public var summary: SessionSummary?
  public var samples: [SessionSample]

  public init(summary: SessionSummary? = nil, samples: [SessionSample] = []) {
    self.summary = summary
    self.samples = samples
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    samples = try c.decodeIfPresent([SessionSample].self, forKey: .samples) ?? []
    summary = try? SessionSummary(from: decoder)
  }

  enum CodingKeys: String, CodingKey {
    case samples
  }
}

/// A past or current stream, from GET /api/history/sessions.
public struct SessionSummary: Decodable, Equatable, Sendable, Identifiable {
  public var uuid: String
  public var clientName: String
  public var appName: String
  public var width: Int
  public var height: Int
  public var targetFps: Int
  public var codec: String
  public var hdr: Bool
  public var yuv444: Bool
  /// Health verdict computed by the service (`"healthy"`, `"degraded"`, `"failed"`, `"unknown"`).
  public var verdict: String
  public var startTime: Date
  /// When it ended, or nil while it runs.
  public var endTime: Date?
  public var durationSeconds: Double
  /// Paired client UUID associated with this session, if recorded.
  public var clientUuid: String
  /// Network path classification (`"usb"`, `"this_mac"`, `"neighbor"`, `"router"`, `"beyond_network"`, or `""`).
  public var connectionPath: String
  /// Resolved virtual display layout (`"extended"`, `"exclusive"`, `"physical"`, or `""`).
  public var layout: String
  /// Effective virtual display scale percent (e.g. 200), or 0 if not recorded.
  public var displayScale: Int
  /// Peer IP address reported for the stream.
  public var clientAddress: String

  public var id: String { uuid }

  public init(uuid: String, clientName: String, appName: String, width: Int = 0, height: Int = 0, targetFps: Int = 0,
              codec: String = "", hdr: Bool = false, yuv444: Bool = false, verdict: String = "unknown",
              startTime: Date, endTime: Date?, durationSeconds: Double,
              clientUuid: String = "", connectionPath: String = "", layout: String = "",
              displayScale: Int = 0, clientAddress: String = "") {
    self.uuid = uuid
    self.clientName = clientName
    self.appName = appName
    self.width = width
    self.height = height
    self.targetFps = targetFps
    self.codec = codec
    self.hdr = hdr
    self.yuv444 = yuv444
    self.verdict = verdict
    self.startTime = startTime
    self.endTime = endTime
    self.durationSeconds = durationSeconds
    self.clientUuid = clientUuid
    self.connectionPath = connectionPath
    self.layout = layout
    self.displayScale = displayScale
    self.clientAddress = clientAddress
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    uuid = try c.decode(String.self, forKey: .uuid)
    clientName = try c.decodeIfPresent(String.self, forKey: .clientName) ?? ""
    appName = try c.decodeIfPresent(String.self, forKey: .appName) ?? ""
    width = try c.decodeIfPresent(Int.self, forKey: .width) ?? 0
    height = try c.decodeIfPresent(Int.self, forKey: .height) ?? 0
    targetFps = try c.decodeIfPresent(Int.self, forKey: .targetFps) ?? 0
    codec = try c.decodeIfPresent(String.self, forKey: .codec) ?? ""
    hdr = try c.decodeIfPresent(Bool.self, forKey: .hdr) ?? false
    yuv444 = try c.decodeIfPresent(Bool.self, forKey: .yuv444) ?? false
    verdict = try c.decodeIfPresent(String.self, forKey: .verdict) ?? "unknown"
    startTime = Date(timeIntervalSince1970: try c.decodeIfPresent(Double.self, forKey: .startTimeUnix) ?? 0)
    let end = try c.decodeIfPresent(Double.self, forKey: .endTimeUnix) ?? 0
    endTime = end > 0 ? Date(timeIntervalSince1970: end) : nil
    durationSeconds = try c.decodeIfPresent(Double.self, forKey: .durationSeconds) ?? 0
    clientUuid = try c.decodeIfPresent(String.self, forKey: .clientUuid) ?? ""
    connectionPath = try c.decodeIfPresent(String.self, forKey: .connectionPath) ?? ""
    layout = try c.decodeIfPresent(String.self, forKey: .layout) ?? ""
    displayScale = try c.decodeIfPresent(Int.self, forKey: .displayScale) ?? 0
    clientAddress = try c.decodeIfPresent(String.self, forKey: .clientAddress) ?? ""
  }

  enum CodingKeys: String, CodingKey {
    case uuid, clientName, appName, width, height, targetFps, codec, hdr, yuv444, verdict
    case startTimeUnix, endTimeUnix, durationSeconds
    case clientUuid, connectionPath, layout, displayScale, clientAddress
  }
}

/// Live host CPU / GPU / RAM utilization from `GET /api/host/stats`.
/// Negative values represent unavailable counters on this platform.
public struct HostStats: Decodable, Equatable, Sendable {
  public var cpuPercent: Double
  public var gpuPercent: Double
  public var ramPercent: Double
  public var ramUsedBytes: UInt64
  public var ramTotalBytes: UInt64
  public var netRxBps: Int64
  public var netTxBps: Int64

  public init(cpuPercent: Double = -1, gpuPercent: Double = -1, ramPercent: Double = -1,
              ramUsedBytes: UInt64 = 0, ramTotalBytes: UInt64 = 0, netRxBps: Int64 = -1, netTxBps: Int64 = -1) {
    self.cpuPercent = cpuPercent
    self.gpuPercent = gpuPercent
    self.ramPercent = ramPercent
    self.ramUsedBytes = ramUsedBytes
    self.ramTotalBytes = ramTotalBytes
    self.netRxBps = netRxBps
    self.netTxBps = netTxBps
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    cpuPercent = try c.decodeIfPresent(Double.self, forKey: .cpuPercent) ?? -1
    gpuPercent = try c.decodeIfPresent(Double.self, forKey: .gpuPercent) ?? -1
    ramPercent = try c.decodeIfPresent(Double.self, forKey: .ramPercent) ?? -1
    ramUsedBytes = try c.decodeIfPresent(UInt64.self, forKey: .ramUsedBytes) ?? 0
    ramTotalBytes = try c.decodeIfPresent(UInt64.self, forKey: .ramTotalBytes) ?? 0
    netRxBps = try c.decodeIfPresent(Int64.self, forKey: .netRxBps) ?? -1
    netTxBps = try c.decodeIfPresent(Int64.self, forKey: .netTxBps) ?? -1
  }

  enum CodingKeys: String, CodingKey {
    case cpuPercent, gpuPercent, ramPercent, ramUsedBytes, ramTotalBytes, netRxBps, netTxBps
  }
}

/// Static host hardware identity from `GET /api/host/info`.
public struct HostInfo: Decodable, Equatable, Sendable {
  public var cpuModel: String
  public var gpuModel: String
  public var cpuLogicalCores: Int
  public var ramTotalBytes: UInt64
  public var netInterface: String
  public var netLinkSpeedMbps: Int

  public init(cpuModel: String = "", gpuModel: String = "", cpuLogicalCores: Int = 0,
              ramTotalBytes: UInt64 = 0, netInterface: String = "", netLinkSpeedMbps: Int = 0) {
    self.cpuModel = cpuModel
    self.gpuModel = gpuModel
    self.cpuLogicalCores = cpuLogicalCores
    self.ramTotalBytes = ramTotalBytes
    self.netInterface = netInterface
    self.netLinkSpeedMbps = netLinkSpeedMbps
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    cpuModel = try c.decodeIfPresent(String.self, forKey: .cpuModel) ?? ""
    gpuModel = try c.decodeIfPresent(String.self, forKey: .gpuModel) ?? ""
    cpuLogicalCores = try c.decodeIfPresent(Int.self, forKey: .cpuLogicalCores) ?? 0
    ramTotalBytes = try c.decodeIfPresent(UInt64.self, forKey: .ramTotalBytes) ?? 0
    netInterface = try c.decodeIfPresent(String.self, forKey: .netInterface) ?? ""
    netLinkSpeedMbps = try c.decodeIfPresent(Int.self, forKey: .netLinkSpeedMbps) ?? 0
  }

  enum CodingKeys: String, CodingKey {
    case cpuModel, gpuModel, cpuLogicalCores, ramTotalBytes, netInterface, netLinkSpeedMbps
  }
}

/// Result of `POST /api/session/bitrate`.
public struct BitrateUpdateResult: Decodable, Equatable, Sendable {
  public var status: Bool
  public var sessionsUpdated: Int
  public var appliedKbps: Int

  public init(status: Bool = false, sessionsUpdated: Int = 0, appliedKbps: Int = 0) {
    self.status = status
    self.sessionsUpdated = sessionsUpdated
    self.appliedKbps = appliedKbps
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    status = try c.decodeIfPresent(Bool.self, forKey: .status) ?? false
    sessionsUpdated = try c.decodeIfPresent(Int.self, forKey: .sessionsUpdated) ?? 0
    appliedKbps = try c.decodeIfPresent(Int.self, forKey: .appliedKbps) ?? 0
  }

  enum CodingKeys: String, CodingKey {
    case status, sessionsUpdated, appliedKbps
  }
}

/// One GitHub release entry reported by `GET /api/updates/status`.
public struct UpdateRelease: Decodable, Equatable, Sendable {
  public var version: String
  public var name: String
  public var url: String
  public var body: String
  public var publishedAt: String
  public var isPrerelease: Bool

  public init(version: String, name: String = "", url: String = "", body: String = "",
              publishedAt: String = "", isPrerelease: Bool = false) {
    self.version = version
    self.name = name
    self.url = url
    self.body = body
    self.publishedAt = publishedAt
    self.isPrerelease = isPrerelease
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    version = try c.decodeIfPresent(String.self, forKey: .version) ?? ""
    name = try c.decodeIfPresent(String.self, forKey: .name) ?? ""
    url = try c.decodeIfPresent(String.self, forKey: .url) ?? ""
    body = try c.decodeIfPresent(String.self, forKey: .body) ?? ""
    publishedAt = try c.decodeIfPresent(String.self, forKey: .publishedAt) ?? ""
    isPrerelease = try c.decodeIfPresent(Bool.self, forKey: .isPrerelease) ?? false
  }

  enum CodingKeys: String, CodingKey {
    case version, name, url, body, publishedAt, isPrerelease
  }
}

/// What the service's last update check learned (`last_check`).
public enum UpdateCheckResult: String, Equatable, Sendable {
  /// No check has finished yet.
  case none
  /// The releases were read.
  case ok
  /// GitHub shows no releases: the repository is private, renamed or gone.
  case unavailable
  /// GitHub couldn't be reached, or answered with an error.
  case failed
}

/// Update status reported by `GET /api/updates/status`.
public struct UpdateStatus: Decodable, Equatable, Sendable {
  public var currentVersion: String
  public var checking: Bool
  public var latestRelease: UpdateRelease?
  public var latestPrerelease: UpdateRelease?
  /// `nil` from a service that predates `last_check`.
  public var lastCheck: UpdateCheckResult?

  public init(currentVersion: String = "", checking: Bool = false,
              latestRelease: UpdateRelease? = nil, latestPrerelease: UpdateRelease? = nil,
              lastCheck: UpdateCheckResult? = nil) {
    self.currentVersion = currentVersion
    self.checking = checking
    self.latestRelease = latestRelease
    self.latestPrerelease = latestPrerelease
    self.lastCheck = lastCheck
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    currentVersion = try c.decodeIfPresent(String.self, forKey: .currentVersion) ?? ""
    checking = try c.decodeIfPresent(Bool.self, forKey: .checking) ?? false
    latestRelease = try c.decodeIfPresent(UpdateRelease.self, forKey: .latestRelease)
    latestPrerelease = try c.decodeIfPresent(UpdateRelease.self, forKey: .latestPrerelease)
    lastCheck = try c.decodeIfPresent(String.self, forKey: .lastCheck).flatMap(UpdateCheckResult.init(rawValue:))
  }

  enum CodingKeys: String, CodingKey {
    case currentVersion, checking, latestRelease, latestPrerelease, lastCheck
  }
}

/// Response from `POST /api/otp` (3-minute one-time pairing code).
public struct OTPResponse: Decodable, Equatable, Sendable {
  public var otp: String
  public var ip: String
  public var name: String

  public init(otp: String, ip: String = "", name: String = "") {
    self.otp = otp
    self.ip = ip
    self.name = name
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    otp = try c.decode(String.self, forKey: .otp)
    ip = try c.decodeIfPresent(String.self, forKey: .ip) ?? ""
    name = try c.decodeIfPresent(String.self, forKey: .name) ?? ""
  }

  enum CodingKeys: String, CodingKey {
    case otp, ip, name
  }
}

/// Relative edge placement for a client virtual display against a physical display.
public enum DisplayEdge: String, CaseIterable, Codable, Equatable, Sendable, Identifiable {
  case left, right, above, below
  public var id: String { rawValue }
}

/// One client display placement entry matching `remote_display_topology::layout_schema_valid`.
public struct DisplayPlacement: Equatable, Sendable {
  public var anchorKind: String
  public var anchorId: String
  public var edge: DisplayEdge
  public var alignment: String
  public var gapPx: Int
  public var primary: Bool?
  public var preserve: Bool?
  public var automaticFallback: Bool?

  public init(anchorKind: String = "physical", anchorId: String, edge: DisplayEdge = .right,
              alignment: String = "center", gapPx: Int = 0, primary: Bool? = nil,
              preserve: Bool? = nil, automaticFallback: Bool? = nil) {
    self.anchorKind = anchorKind
    self.anchorId = anchorId
    self.edge = edge
    self.alignment = alignment
    self.gapPx = gapPx
    self.primary = primary
    self.preserve = preserve
    self.automaticFallback = automaticFallback
  }

  func jsonObject() -> [String: Any] {
    var obj: [String: Any] = [
      "anchor_kind": anchorKind,
      "anchor_id": anchorId,
      "edge": edge.rawValue,
      "alignment": alignment,
      "gap_px": gapPx,
    ]
    if let primary { obj["primary"] = primary }
    if let preserve { obj["preserve"] = preserve }
    if let automaticFallback { obj["automatic_fallback"] = automaticFallback }
    return obj
  }
}

extension DisplayPlacement: Decodable {
  enum CodingKeys: String, CodingKey {
    case anchorKind, anchorId, edge, alignment, gapPx, primary, preserve, automaticFallback
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    anchorKind = try c.decodeIfPresent(String.self, forKey: .anchorKind) ?? "physical"
    anchorId = try c.decodeIfPresent(String.self, forKey: .anchorId) ?? ""
    let rawEdge = try c.decodeIfPresent(String.self, forKey: .edge) ?? "right"
    edge = DisplayEdge(rawValue: rawEdge) ?? .right
    alignment = try c.decodeIfPresent(String.self, forKey: .alignment) ?? "center"
    gapPx = try c.decodeIfPresent(Int.self, forKey: .gapPx) ?? 0
    primary = try c.decodeIfPresent(Bool.self, forKey: .primary)
    preserve = try c.decodeIfPresent(Bool.self, forKey: .preserve)
    automaticFallback = try c.decodeIfPresent(Bool.self, forKey: .automaticFallback)
  }
}

/// Physical or client display node reported by `GET /api/clients/display-layout`.
public struct DisplayTopologyNode: Decodable, Equatable, Sendable, Identifiable {
  public var id: String
  public var label: String
  public var kind: String
  public var active: Bool
  public var primary: Bool
  /// The mode it is in, in pixels. The service keeps reporting a physical display's after turning
  /// it off for a stream.
  public var mode: Mode?

  public struct Mode: Decodable, Equatable, Sendable {
    public var width: Int
    public var height: Int
    public var refreshHz: Int

    public init(width: Int, height: Int, refreshHz: Int) {
      self.width = width
      self.height = height
      self.refreshHz = refreshHz
    }
  }

  public init(id: String, label: String, kind: String = "physical", active: Bool = true, primary: Bool = false,
              mode: Mode? = nil) {
    self.id = id
    self.label = label
    self.kind = kind
    self.active = active
    self.primary = primary
    self.mode = mode
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    id = try c.decodeIfPresent(String.self, forKey: .id) ?? ""
    label = try c.decodeIfPresent(String.self, forKey: .label) ?? ""
    kind = try c.decodeIfPresent(String.self, forKey: .kind) ?? "physical"
    active = try c.decodeIfPresent(Bool.self, forKey: .active) ?? true
    primary = try c.decodeIfPresent(Bool.self, forKey: .primary) ?? false
    mode = try? c.decodeIfPresent(Mode.self, forKey: .mode)
  }

  enum CodingKeys: String, CodingKey {
    case id, label, kind, active, primary, mode
  }
}

/// Saved remote display layout document (`version: 1`, `placements: { clientUUID: placement }`).
public struct DisplayLayoutDocument: Decodable, Equatable, Sendable {
  public var version: Int
  public var placements: [String: DisplayPlacement]

  public init(version: Int = 1, placements: [String: DisplayPlacement] = [:]) {
    self.version = version
    self.placements = placements
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    version = try c.decodeIfPresent(Int.self, forKey: .version) ?? 1
    placements = try c.decodeIfPresent([String: DisplayPlacement].self, forKey: .placements) ?? [:]
  }

  public func jsonObject() -> [String: Any] {
    [
      "version": version,
      "placements": placements.mapValues { $0.jsonObject() },
    ]
  }

  enum CodingKeys: String, CodingKey {
    case version, placements
  }
}

/// Full snapshot from `GET /api/clients/display-layout`.
public struct ClientDisplayLayoutSnapshot: Decodable, Equatable, Sendable {
  public var nodes: [DisplayTopologyNode]
  public var layout: DisplayLayoutDocument

  public init(nodes: [DisplayTopologyNode] = [], layout: DisplayLayoutDocument = DisplayLayoutDocument()) {
    self.nodes = nodes
    self.layout = layout
  }

  /// This Mac's own displays, the main one first.
  public var physicalNodes: [DisplayTopologyNode] {
    let physical = nodes.filter { $0.kind == "physical" }
    return physical.filter(\.primary) + physical.filter { !$0.primary }
  }

  /// The primary physical display on this Mac (fallback to first active physical display).
  public var primaryPhysicalNode: DisplayTopologyNode? {
    nodes.first(where: { $0.kind == "physical" && $0.primary }) ?? nodes.first(where: { $0.kind == "physical" })
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    nodes = try c.decodeIfPresent([DisplayTopologyNode].self, forKey: .nodes) ?? []
    layout = try c.decodeIfPresent(DisplayLayoutDocument.self, forKey: .layout) ?? DisplayLayoutDocument()
  }

  enum CodingKeys: String, CodingKey {
    case nodes, layout
  }
}

/// Permission bitmask matching `crypto::PERM` in `src/crypto.h`.
public struct ClientPermissions: OptionSet, Equatable, Sendable {
  public let rawValue: UInt32
  public init(rawValue: UInt32) { self.rawValue = rawValue }

  public static let inputController = ClientPermissions(rawValue: 1 << 8)
  public static let inputTouch      = ClientPermissions(rawValue: 1 << 9)
  public static let inputPen        = ClientPermissions(rawValue: 1 << 10)
  public static let inputMouse      = ClientPermissions(rawValue: 1 << 11)
  public static let inputKeyboard   = ClientPermissions(rawValue: 1 << 12)

  public static let clipboardSet    = ClientPermissions(rawValue: 1 << 16)
  public static let clipboardRead   = ClientPermissions(rawValue: 1 << 17)
  public static let fileUpload      = ClientPermissions(rawValue: 1 << 18)
  public static let fileDownload    = ClientPermissions(rawValue: 1 << 19)
  public static let serverCmd       = ClientPermissions(rawValue: 1 << 20)

  public static let list            = ClientPermissions(rawValue: 1 << 24)
  public static let view            = ClientPermissions(rawValue: 1 << 25)
  public static let launch          = ClientPermissions(rawValue: 1 << 26)

  public static let touchAndPen: ClientPermissions = [.inputTouch, .inputPen]
  public static let keyboardAndMouse: ClientPermissions = [.inputKeyboard, .inputMouse]
  public static let clipboard: ClientPermissions = [.clipboardSet, .clipboardRead]
  public static let defaultNewClient: ClientPermissions = [.list, .view]
  public static let all: ClientPermissions = [
    .inputController, .inputTouch, .inputPen, .inputMouse, .inputKeyboard,
    .clipboardSet, .clipboardRead, .fileUpload, .fileDownload, .serverCmd,
    .list, .view, .launch,
  ]

  /// Whether a client has no input or launch rights (view-only, typical for 2nd+ paired device).
  public var isViewOnly: Bool {
    intersection([.inputTouch, .inputPen, .inputKeyboard, .inputMouse, .inputController, .launch]).isEmpty
  }
}

/// Command entry attached to a paired client (`do` / `undo` arrays in `/api/clients/list`).
public struct ClientCommandEntry: Codable, Equatable, Sendable {
  public var cmd: String
  public var elevated: Bool

  public init(cmd: String, elevated: Bool = false) {
    self.cmd = cmd
    self.elevated = elevated
  }
}

/// A paired device, from GET /api/clients/list.
/// Keeps every field that `POST /api/clients/update` overwrites so editing one setting never
/// clobbers advanced configuration in `sunshine.conf`.
public struct PairedClient: Decodable, Equatable, Sendable, Identifiable {
  public var uuid: String
  public var name: String
  /// Whether it is streaming now.
  public var connected: Bool
  /// When it last connected, or nil.
  public var lastSeen: Date?
  /// When this device was paired, or nil for devices paired before timestamps were recorded.
  public var pairedAt: Date?
  /// Permission bitmask (`crypto::PERM`).
  public var perm: UInt32
  /// Optional per-device virtual display layout override (`""`, `"extended"`, `"exclusive"`, `"automatic"`).
  public var virtualDisplayLayout: String
  /// Per-client config overrides (such as `dd_virtual_display_scale`).
  public var configOverrides: [String: String]

  // Pass-through fields preserved on POST /api/clients/update
  public var displayMode: String
  public var hdrProfile: String?
  public var outputNameOverride: String
  public var virtualDisplayMode: String
  public var enableLegacyOrdering: Bool
  public var allowClientCommands: Bool
  public var alwaysUseVirtualDisplay: Bool
  public var requestedResolutionOnly: Bool
  public var prefer10BitSdr: Bool
  public var allowSleep: Bool
  public var enabled: Bool
  public var doCmds: [ClientCommandEntry]
  public var undoCmds: [ClientCommandEntry]

  public var id: String { uuid }

  public var permissions: ClientPermissions {
    get { ClientPermissions(rawValue: perm) }
    set { perm = newValue.rawValue }
  }

  /// The virtual display's size and refresh rate for this device, or nil for those it asks for.
  public var displayModeOverride: ClientDisplayMode? {
    get { ClientDisplayMode(displayMode) }
    set { displayMode = newValue?.text ?? "" }
  }

  /// Configured per-device UI scale override, or nil when following the global default.
  public var virtualDisplayScaleOverride: Int? {
    get { configOverrides[ServiceConfig.Key.virtualDisplayScale].flatMap(Int.init) }
    set {
      if let newValue {
        configOverrides[ServiceConfig.Key.virtualDisplayScale] = String(newValue)
      } else {
        configOverrides.removeValue(forKey: ServiceConfig.Key.virtualDisplayScale)
      }
    }
  }

  public init(uuid: String, name: String, connected: Bool = false, lastSeen: Date? = nil, pairedAt: Date? = nil,
              perm: UInt32 = ClientPermissions.all.rawValue, virtualDisplayLayout: String = "",
              configOverrides: [String: String] = [:], displayMode: String = "", hdrProfile: String? = nil,
              outputNameOverride: String = "", virtualDisplayMode: String = "", enableLegacyOrdering: Bool = true,
              allowClientCommands: Bool = true, alwaysUseVirtualDisplay: Bool = false,
              requestedResolutionOnly: Bool = false, prefer10BitSdr: Bool = false, allowSleep: Bool = true,
              enabled: Bool = true, doCmds: [ClientCommandEntry] = [], undoCmds: [ClientCommandEntry] = []) {
    self.uuid = uuid
    self.name = name
    self.connected = connected
    self.lastSeen = lastSeen
    self.pairedAt = pairedAt
    self.perm = perm
    self.virtualDisplayLayout = virtualDisplayLayout
    self.configOverrides = configOverrides
    self.displayMode = displayMode
    self.hdrProfile = hdrProfile
    self.outputNameOverride = outputNameOverride
    self.virtualDisplayMode = virtualDisplayMode
    self.enableLegacyOrdering = enableLegacyOrdering
    self.allowClientCommands = allowClientCommands
    self.alwaysUseVirtualDisplay = alwaysUseVirtualDisplay
    self.requestedResolutionOnly = requestedResolutionOnly
    self.prefer10BitSdr = prefer10BitSdr
    self.allowSleep = allowSleep
    self.enabled = enabled
    self.doCmds = doCmds
    self.undoCmds = undoCmds
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    uuid = try c.decode(String.self, forKey: .uuid)
    name = try c.decodeIfPresent(String.self, forKey: .name) ?? ""
    connected = try c.decodeIfPresent(Bool.self, forKey: .connected) ?? false
    if let seen = try c.decodeIfPresent(Double.self, forKey: .lastSeen), seen > 0 {
      lastSeen = Date(timeIntervalSince1970: seen)
    } else {
      lastSeen = nil
    }
    if let paired = try c.decodeIfPresent(Double.self, forKey: .pairedAt), paired > 0 {
      pairedAt = Date(timeIntervalSince1970: paired)
    } else {
      pairedAt = nil
    }
    perm = try c.decodeIfPresent(UInt32.self, forKey: .perm) ?? ClientPermissions.all.rawValue
    virtualDisplayLayout = try c.decodeIfPresent(String.self, forKey: .virtualDisplayLayout) ?? ""
    if let rawOverrides = try? c.decodeIfPresent([String: StringifiedJSONValue].self, forKey: .configOverrides) {
      configOverrides = rawOverrides.mapValues(\.stringValue)
    } else {
      configOverrides = [:]
    }
    displayMode = try c.decodeIfPresent(String.self, forKey: .displayMode) ?? ""
    hdrProfile = try c.decodeIfPresent(String.self, forKey: .hdrProfile)
    outputNameOverride = try c.decodeIfPresent(String.self, forKey: .outputNameOverride) ?? ""
    if let modeStr = try? c.decodeIfPresent(String.self, forKey: .virtualDisplayMode) {
      virtualDisplayMode = modeStr
    } else if let modeInt = try? c.decodeIfPresent(Int.self, forKey: .virtualDisplayMode) {
      virtualDisplayMode = String(modeInt)
    } else {
      virtualDisplayMode = ""
    }
    enableLegacyOrdering = try c.decodeIfPresent(Bool.self, forKey: .enableLegacyOrdering) ?? true
    allowClientCommands = try c.decodeIfPresent(Bool.self, forKey: .allowClientCommands) ?? true
    alwaysUseVirtualDisplay = try c.decodeIfPresent(Bool.self, forKey: .alwaysUseVirtualDisplay) ?? false
    requestedResolutionOnly = try c.decodeIfPresent(Bool.self, forKey: .requestedResolutionOnly) ?? false
    prefer10BitSdr = try c.decodeIfPresent(Bool.self, forKey: .prefer10BitSdr) ?? false
    allowSleep = try c.decodeIfPresent(Bool.self, forKey: .allowSleep) ?? true
    enabled = try c.decodeIfPresent(Bool.self, forKey: .enabled) ?? true
    doCmds = try c.decodeIfPresent([ClientCommandEntry].self, forKey: .do) ?? []
    undoCmds = try c.decodeIfPresent([ClientCommandEntry].self, forKey: .undo) ?? []
  }

  /// Builds a complete JSON payload for `POST /api/clients/update` without losing any pass-through fields.
  public func updatePayload() -> [String: Any] {
    var json: [String: Any] = [
      "uuid": uuid,
      "name": name,
      "display_mode": displayMode,
      "output_name_override": outputNameOverride,
      "virtual_display_mode": virtualDisplayMode,
      "virtual_display_layout": virtualDisplayLayout,
      "perm": perm,
      "enable_legacy_ordering": enableLegacyOrdering,
      "allow_client_commands": allowClientCommands,
      "always_use_virtual_display": alwaysUseVirtualDisplay,
      "requested_resolution_only": requestedResolutionOnly,
      "prefer_10bit_sdr": prefer10BitSdr,
      "allow_sleep": allowSleep,
      "enabled": enabled,
      "config_overrides": configOverrides,
      "do": doCmds.map { ["cmd": $0.cmd, "elevated": $0.elevated] },
      "undo": undoCmds.map { ["cmd": $0.cmd, "elevated": $0.elevated] },
    ]
    if let hdrProfile {
      json["hdr_profile"] = hdrProfile
    }
    return json
  }

  enum CodingKeys: String, CodingKey {
    case uuid, name, connected, lastSeen, pairedAt, perm, virtualDisplayLayout, configOverrides
    case displayMode, hdrProfile, outputNameOverride, virtualDisplayMode
    case enableLegacyOrdering, allowClientCommands, alwaysUseVirtualDisplay
    case requestedResolutionOnly, prefer10BitSdr, allowSleep, enabled
    case `do`, undo
  }
}

/// Decodes heterogeneous JSON primitives (String, Bool, Int, Double) into their string representation
/// for pass-through `config_overrides` dictionaries.
private struct StringifiedJSONValue: Decodable {
  let stringValue: String

  init(from decoder: any Decoder) throws {
    let single = try decoder.singleValueContainer()
    if let s = try? single.decode(String.self) {
      stringValue = s
    } else if let b = try? single.decode(Bool.self) {
      stringValue = b ? "true" : "false"
    } else if let i = try? single.decode(Int.self) {
      stringValue = String(i)
    } else if let d = try? single.decode(Double.self) {
      stringValue = String(d)
    } else {
      stringValue = ""
    }
  }
}

/// One prep-cmd entry (`do` / `undo`) attached to an app in `apps.json`.
public struct AppPrepCommand: Codable, Equatable, Sendable, Identifiable {
  public var id = UUID()
  public var doCmd: String
  public var undoCmd: String

  public init(doCmd: String = "", undoCmd: String = "") {
    self.doCmd = doCmd
    self.undoCmd = undoCmd
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    doCmd = try c.decodeIfPresent(String.self, forKey: .doCmd) ?? ""
    undoCmd = try c.decodeIfPresent(String.self, forKey: .undoCmd) ?? ""
  }

  public func encode(to encoder: any Encoder) throws {
    var c = encoder.container(keyedBy: CodingKeys.self)
    try c.encode(doCmd, forKey: .doCmd)
    try c.encode(undoCmd, forKey: .undoCmd)
  }

  enum CodingKeys: String, CodingKey {
    case doCmd = "do"
    case undoCmd = "undo"
  }
}

extension AppPrepCommand {
  /// Read the commands in `global_prep_cmd`: a JSON list, written out in the config file.
  static func decodeList(_ text: String?) -> [AppPrepCommand] {
    guard let text, let commands = try? JSONDecoder().decode([AppPrepCommand].self, from: Data(text.utf8)) else {
      return []
    }
    return commands
  }

  /// Write commands for `global_prep_cmd`, or an empty string, which removes the setting, when
  /// there are none.
  ///
  /// The service finds the end of a list in its config file by counting brackets, those inside
  /// strings included, and drops what follows a `#`. So both are written as JSON escapes.
  public static func encodeList(_ commands: [AppPrepCommand]) -> String {
    let entries = commands.filter { !$0.doCmd.isEmpty || !$0.undoCmd.isEmpty }
      .map { ["do": $0.doCmd, "undo": $0.undoCmd] }
    guard !entries.isEmpty,
          let data = try? JSONSerialization.data(withJSONObject: entries, options: [.sortedKeys, .withoutEscapingSlashes])
    else {
      return ""
    }
    let inner = String(decoding: data, as: UTF8.self).dropFirst().dropLast()
      .replacingOccurrences(of: "[", with: #"\u005b"#)
      .replacingOccurrences(of: "]", with: #"\u005d"#)
      .replacingOccurrences(of: "#", with: #"\u0023"#)
    return "[\(inner)]"
  }
}

/// The size and refresh rate of the virtual display a device gets, in place of those it asks for
/// (`display_mode`, written as `2560x1440x60`). The video keeps the device's own size and rate.
public struct ClientDisplayMode: Equatable, Hashable, Sendable {
  public var width: Int
  public var height: Int
  /// In Hz.
  public var refreshRate: Double

  public static let widthRange = 640...7680
  public static let heightRange = 480...4320

  public init(width: Int, height: Int, refreshRate: Double) {
    self.width = width
    self.height = height
    self.refreshRate = refreshRate
  }

  /// Read a mode the way the service does: a refresh rate of 1000 or more is in millihertz.
  public init?(_ text: String) {
    let parts = text.split(separator: "x", omittingEmptySubsequences: false)
    guard parts.count == 3, let width = Int(parts[0]), let height = Int(parts[1]), let rate = Double(parts[2]),
          width > 0, height > 0, rate > 0
    else {
      return nil
    }
    self.init(width: width, height: height, refreshRate: rate >= 1000 ? rate / 1000 : rate)
  }

  /// The mode as the service stores it.
  public var text: String {
    "\(width)x\(height)x\(refreshText)"
  }

  /// The refresh rate without a needless fraction, such as `60` or `59.94`.
  public var refreshText: String {
    refreshRate == refreshRate.rounded() ? String(Int(refreshRate)) : String(refreshRate)
  }

  /// Whether a virtual display can have this size: within range, and even, as video needs.
  public static func isValidSize(width: Int, height: Int) -> Bool {
    widthRange.contains(width) && heightRange.contains(height) && width.isMultiple(of: 2) && height.isMultiple(of: 2)
  }
}

/// Arbitrary JSON value used to preserve unmodeled fields in `apps.json` across edits.
public enum JSONValue: Codable, Equatable, Sendable {
  case string(String)
  case int(Int64)
  case double(Double)
  case bool(Bool)
  case array([JSONValue])
  case object([String: JSONValue])
  case null

  public init(from decoder: any Decoder) throws {
    let single = try decoder.singleValueContainer()
    if single.decodeNil() {
      self = .null
    } else if let b = try? single.decode(Bool.self) {
      self = .bool(b)
    } else if let i = try? single.decode(Int64.self) {
      self = .int(i)
    } else if let d = try? single.decode(Double.self) {
      self = .double(d)
    } else if let s = try? single.decode(String.self) {
      self = .string(s)
    } else if let arr = try? single.decode([JSONValue].self) {
      self = .array(arr)
    } else if let obj = try? single.decode([String: JSONValue].self) {
      self = .object(obj)
    } else {
      throw DecodingError.dataCorruptedError(in: single, debugDescription: "Unsupported JSON value")
    }
  }

  public func encode(to encoder: any Encoder) throws {
    var single = encoder.singleValueContainer()
    switch self {
    case .string(let v): try single.encode(v)
    case .int(let v): try single.encode(v)
    case .double(let v): try single.encode(v)
    case .bool(let v): try single.encode(v)
    case .array(let v): try single.encode(v)
    case .object(let v): try single.encode(v)
    case .null: try single.encodeNil()
    }
  }

  /// Convert into Foundation types accepted by `JSONSerialization`.
  public func foundationValue() -> Any {
    switch self {
    case .string(let v): v
    case .int(let v): v
    case .double(let v): v
    case .bool(let v): v
    case .array(let v): v.map { $0.foundationValue() }
    case .object(let v): v.mapValues { $0.foundationValue() }
    case .null: NSNull()
    }
  }
}

private struct DynamicCodingKey: CodingKey {
  var stringValue: String
  var intValue: Int?

  init?(stringValue: String) {
    self.stringValue = stringValue
  }

  init?(intValue: Int) {
    self.stringValue = String(intValue)
    self.intValue = intValue
  }
}

/// One configured app entry from `GET /api/apps`.
/// Preserves unknown pass-through keys (such as `config-overrides`, `state-cmd`, etc.) so
/// editing in the native app never discards advanced `apps.json` fields.
public struct AppEntry: Decodable, Equatable, Sendable, Identifiable {
  public var uuid: String
  public var name: String
  public var cmd: String
  public var detached: [String]
  public var workingDir: String
  public var imagePath: String
  public var virtualDisplayLayout: String?
  public var autoDetach: Bool
  public var waitAll: Bool
  public var terminateOnPause: Bool
  public var allowClientCommands: Bool
  public var excludeGlobalPrepCmd: Bool
  public var prepCmds: [AppPrepCommand]
  /// Pass-through unmodeled JSON fields preserved on `POST /api/apps`.
  public var extraFields: [String: JSONValue]

  public var id: String { uuid.isEmpty ? name : uuid }

  /// Whether this entry is one of the built-in macOS Desktop entries.
  public var isBuiltInDesktop: Bool {
    cmd.isEmpty && detached.isEmpty && (
      name == "Desktop" || name.hasPrefix("Desktop ·") ||
      name == "桌面" || name.hasPrefix("桌面 ·") ||
      virtualDisplayLayout == "automatic" || virtualDisplayLayout == "extended" || virtualDisplayLayout == "exclusive"
    )
  }

  public init(uuid: String = "", name: String, cmd: String = "", detached: [String] = [],
              workingDir: String = "", imagePath: String = "", virtualDisplayLayout: String? = nil,
              autoDetach: Bool = true, waitAll: Bool = true, terminateOnPause: Bool = false,
              allowClientCommands: Bool = true, excludeGlobalPrepCmd: Bool = false,
              prepCmds: [AppPrepCommand] = [], extraFields: [String: JSONValue] = [:]) {
    self.uuid = uuid
    self.name = name
    self.cmd = cmd
    self.detached = detached
    self.workingDir = workingDir
    self.imagePath = imagePath
    self.virtualDisplayLayout = virtualDisplayLayout
    self.autoDetach = autoDetach
    self.waitAll = waitAll
    self.terminateOnPause = terminateOnPause
    self.allowClientCommands = allowClientCommands
    self.excludeGlobalPrepCmd = excludeGlobalPrepCmd
    self.prepCmds = prepCmds
    self.extraFields = extraFields
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    uuid = try c.decodeIfPresent(String.self, forKey: .uuid) ?? ""
    name = try c.decodeIfPresent(String.self, forKey: .name) ?? ""
    cmd = try c.decodeIfPresent(String.self, forKey: .cmd) ?? ""
    detached = try c.decodeIfPresent([String].self, forKey: .detached) ?? []
    workingDir = try c.decodeIfPresent(String.self, forKey: .workingDir) ?? ""
    imagePath = try c.decodeIfPresent(String.self, forKey: .imagePath) ?? ""
    virtualDisplayLayout = try c.decodeIfPresent(String.self, forKey: .virtualDisplayLayout)
    autoDetach = try c.decodeIfPresent(Bool.self, forKey: .autoDetach) ?? true
    waitAll = try c.decodeIfPresent(Bool.self, forKey: .waitAll) ?? true
    terminateOnPause = try c.decodeIfPresent(Bool.self, forKey: .terminateOnPause) ?? false
    allowClientCommands = try c.decodeIfPresent(Bool.self, forKey: .allowClientCommands) ?? true
    excludeGlobalPrepCmd = try c.decodeIfPresent(Bool.self, forKey: .excludeGlobalPrepCmd) ?? false
    prepCmds = try c.decodeIfPresent([AppPrepCommand].self, forKey: .prepCmds) ?? []

    let knownKeys: Set<String> = [
      "uuid", "name", "cmd", "detached", "working-dir", "image-path",
      "virtual-display-layout", "auto-detach", "wait-all", "terminate-on-pause",
      "allow-client-commands", "exclude-global-prep-cmd", "prep-cmd", "index",
    ]
    var preserved: [String: JSONValue] = [:]
    if let dynamic = try? decoder.container(keyedBy: DynamicCodingKey.self) {
      for key in dynamic.allKeys where !knownKeys.contains(key.stringValue) {
        if let value = try? dynamic.decode(JSONValue.self, forKey: key) {
          preserved[key.stringValue] = value
        }
      }
    }
    extraFields = preserved
  }

  /// Builds the JSON payload for `POST /api/apps`, preserving any pass-through `extraFields`.
  public func savePayload(index: Int?) -> [String: Any] {
    var json: [String: Any] = extraFields.mapValues { $0.foundationValue() }
    json["name"] = name
    json["index"] = index ?? -1
    json["auto-detach"] = autoDetach
    json["wait-all"] = waitAll
    json["terminate-on-pause"] = terminateOnPause
    json["allow-client-commands"] = allowClientCommands
    json["exclude-global-prep-cmd"] = excludeGlobalPrepCmd

    if !uuid.isEmpty { json["uuid"] = uuid }
    if !cmd.isEmpty { json["cmd"] = cmd } else { json.removeValue(forKey: "cmd") }
    if !detached.isEmpty { json["detached"] = detached } else { json.removeValue(forKey: "detached") }
    if !workingDir.isEmpty { json["working-dir"] = workingDir } else { json.removeValue(forKey: "working-dir") }
    if !imagePath.isEmpty { json["image-path"] = imagePath } else { json.removeValue(forKey: "image-path") }
    if let layout = virtualDisplayLayout, !layout.isEmpty {
      json["virtual-display-layout"] = layout
    } else {
      json.removeValue(forKey: "virtual-display-layout")
    }
    let nonEmptyPrep = prepCmds.filter { !$0.doCmd.isEmpty || !$0.undoCmd.isEmpty }
    if !nonEmptyPrep.isEmpty {
      json["prep-cmd"] = nonEmptyPrep.map { ["do": $0.doCmd, "undo": $0.undoCmd] }
    } else {
      json.removeValue(forKey: "prep-cmd")
    }
    return json
  }

  enum CodingKeys: String, CodingKey {
    case uuid, name, cmd, detached
    case workingDir = "working-dir"
    case imagePath = "image-path"
    case virtualDisplayLayout = "virtual-display-layout"
    case autoDetach = "auto-detach"
    case waitAll = "wait-all"
    case terminateOnPause = "terminate-on-pause"
    case allowClientCommands = "allow-client-commands"
    case excludeGlobalPrepCmd = "exclude-global-prep-cmd"
    case prepCmds = "prep-cmd"
  }
}

/// State of one macOS privacy permission from `GET /api/macos/permissions`.
public enum PermissionState: String, Decodable, Equatable, Sendable {
  case granted
  case denied
  case unknown
  case systemManaged = "system_managed"

  public init(from decoder: any Decoder) throws {
    let raw = try decoder.singleValueContainer().decode(String.self)
    self = PermissionState(rawValue: raw) ?? .unknown
  }
}

/// macOS privacy permissions reported by `GET /api/macos/permissions`.
public struct MacOSPermissions: Decodable, Equatable, Sendable {
  public var screenRecording: PermissionState
  public var systemAudio: PermissionState
  public var accessibility: PermissionState
  public var localNetwork: PermissionState

  public init(screenRecording: PermissionState = .unknown, systemAudio: PermissionState = .systemManaged,
              accessibility: PermissionState = .unknown, localNetwork: PermissionState = .unknown) {
    self.screenRecording = screenRecording
    self.systemAudio = systemAudio
    self.accessibility = accessibility
    self.localNetwork = localNetwork
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    screenRecording = try c.decodeIfPresent(PermissionState.self, forKey: .screenRecording) ?? .unknown
    systemAudio = try c.decodeIfPresent(PermissionState.self, forKey: .systemAudio) ?? .systemManaged
    accessibility = try c.decodeIfPresent(PermissionState.self, forKey: .accessibility) ?? .unknown
    localNetwork = try c.decodeIfPresent(PermissionState.self, forKey: .localNetwork) ?? .unknown
  }

  /// Whether any checkable permission is explicitly denied and needs user action.
  public var hasActionableIssue: Bool {
    screenRecording == .denied || systemAudio == .denied || accessibility == .denied || localNetwork == .denied
  }

  enum CodingKeys: String, CodingKey {
    case screenRecording, systemAudio, accessibility, localNetwork
  }
}

/// The settings the app shows, from GET /api/config, which answers with the config file's
/// entries as strings. A setting that isn't in the file has the service's default.
public struct ServiceConfig: Equatable, Sendable {
  /// The name devices see, or nil when the config leaves it to the Mac's host name.
  public var hostName: String?
  /// Whether an iPad plugged in over USB can stream through the cable (usb_wired_streaming_enabled).
  public var usbWiredStreaming: Bool
  /// Whether devices' microphones play into the Mac's virtual microphone (stream_mic).
  public var streamMicrophone: Bool
  /// The app and service language (locale), such as zh or en, or nil for the system default.
  public var locale: String?
  /// Global default virtual display scale percent (`dd_virtual_display_scale`; -1 = auto, 0 = 100%).
  public var virtualDisplayScale: Int
  /// Advertised HEVC mode (`hevc_mode`: 0 = auto/HDR, 1 = disabled, 2 = SDR only, 3 = HDR forced).
  public var hevcMode: Int
  /// Advertised AV1 mode (`av1_mode`: 0 = auto, 1 = disabled, 2 = SDR only, 3 = HDR forced).
  public var av1Mode: Int
  /// Maximum client bitrate ceiling in kbps (`max_bitrate`; 0 = unlimited).
  public var maxBitrateKbps: Int
  /// Idle-frame timing target in FPS (`minimum_fps_target`; default 20).
  public var minimumFpsTarget: Int
  /// Keep the virtual display alive when the client pauses (`virtual_display_keep_while_paused`).
  public var keepVirtualDisplayWhilePaused: Bool
  /// Auto-cleanup timeout in seconds for a paused virtual display (`dd_paused_virtual_display_timeout_secs`; 0 = never).
  public var pausedVirtualDisplayTimeoutSecs: Int
  /// Whether closing a MacBook lid ends active streams (`lid_close_ends_streams`).
  public var lidCloseEndsStreams: Bool
  /// Whether the displays turn off after a client disconnects (`display_off_on_client_disconnect`).
  public var displayOffOnClientDisconnect: Bool
  /// Advertise pen and touch input capability (`native_pen_touch`).
  public var nativePenTouch: Bool
  /// Stream Mac audio to the client (`stream_audio`).
  public var streamAudio: Bool
  /// Address family (`address_family`: `"ipv4"` or `"both"`).
  public var addressFamily: String
  /// Base streaming port (`port`, default 47989).
  public var basePort: Int
  /// Automatic router port mapping via UPnP (`upnp`).
  public var upnp: Bool
  /// Allow new clients to submit pairing requests (`enable_pairing`).
  public var enablePairing: Bool
  /// Advertise this host via Bonjour/mDNS on the local network (`enable_discovery`).
  public var enableDiscovery: Bool
  /// Minimum log level (`min_log_level`, e.g. `"debug"`, `"info"`, `"warning"`).
  public var minLogLevel: String
  /// Optional legacy configured audio sink (`audio_sink`).
  public var audioSink: String?
  /// Audio codec (`audio_format`: `"opus"`, `"ac3"`, `"eac3"`).
  public var audioFormat: String
  /// High quality Dolby AC-3 / E-AC-3 audio bitrate (`high_quality_audio`).
  public var highQualityAudio: Bool
  /// Keep host default output device unchanged during streaming (`keep_sink_default`).
  public var keepSinkDefault: Bool
  /// VideoToolbox real-time encoding priority (`vt_realtime`).
  public var vtRealtime: Bool
  /// VideoToolbox H.264 entropy coder (`vt_coder`: `"auto"`, `"cabac"`, `"cavlc"`).
  public var vtCoder: String
  /// VideoToolbox software encoder policy (`vt_software`: `"auto"`, `"disabled"`, `"allowed"`, `"forced"`).
  public var vtSoftware: String
  /// Forward Error Correction packet overhead percent (`fec_percentage`, 0–255).
  public var fecPercentage: Int
  /// Adaptive host video packet pacing (`host_adaptive_pacing`).
  public var hostAdaptivePacing: Bool
  /// LAN stream encryption (`lan_encryption_mode`: 0 = off, 1 = opportunistic, 2 = mandatory).
  public var lanEncryptionMode: Int
  /// WAN stream encryption (`wan_encryption_mode`: 0 = off, 1 = opportunistic, 2 = mandatory).
  public var wanEncryptionMode: Int
  /// Optional manually specified external IP / hostname (`external_ip`).
  public var externalIP: String?
  /// Forward high-resolution trackpad / wheel scrolling (`high_resolution_scrolling`).
  public var highResolutionScrolling: Bool
  /// Allow client mouse input (`mouse`).
  public var enableMouse: Bool
  /// Allow client keyboard input (`keyboard`).
  public var enableKeyboard: Bool
  /// Allow client game controller input (`controller`).
  public var enableController: Bool
  /// Commands run before and after every app (`global_prep_cmd`).
  public var globalPrepCmds: [AppPrepCommand]
  /// Whether devices show apps in the service's order. They sort by name otherwise.
  public var keepsAppOrder: Bool
  /// Days an ended stream stays in the history, or 0 to keep all (`session_history_ttl_days`).
  public var historyDays: Int

  /// Whether IPv6 listening is enabled (`address_family == "both"`).
  public var ipv6Enabled: Bool {
    addressFamily.lowercased() == "both"
  }

  public init(hostName: String? = nil, usbWiredStreaming: Bool = false, streamMicrophone: Bool = true,
              locale: String? = nil, virtualDisplayScale: Int = 0, hevcMode: Int = 0, av1Mode: Int = 0,
              maxBitrateKbps: Int = 0, minimumFpsTarget: Int = 20,
              keepVirtualDisplayWhilePaused: Bool = true, pausedVirtualDisplayTimeoutSecs: Int = 7200,
              lidCloseEndsStreams: Bool = true, displayOffOnClientDisconnect: Bool = false,
              nativePenTouch: Bool = true, streamAudio: Bool = true,
              addressFamily: String = "ipv4", basePort: Int = 47989, upnp: Bool = false,
              enablePairing: Bool = true, enableDiscovery: Bool = true, minLogLevel: String = "info",
              audioSink: String? = nil, audioFormat: String = "opus", highQualityAudio: Bool = false,
              keepSinkDefault: Bool = true, vtRealtime: Bool = true, vtCoder: String = "auto",
              vtSoftware: String = "auto", fecPercentage: Int = 20,
              hostAdaptivePacing: Bool = false, lanEncryptionMode: Int = 0, wanEncryptionMode: Int = 1,
              externalIP: String? = nil,
              highResolutionScrolling: Bool = true, enableMouse: Bool = true,
              enableKeyboard: Bool = true, enableController: Bool = true,
              globalPrepCmds: [AppPrepCommand] = [], keepsAppOrder: Bool = false, historyDays: Int = 0) {
    self.hostName = hostName
    self.usbWiredStreaming = usbWiredStreaming
    self.streamMicrophone = streamMicrophone
    self.locale = locale
    self.virtualDisplayScale = virtualDisplayScale
    self.hevcMode = hevcMode
    self.av1Mode = av1Mode
    self.maxBitrateKbps = maxBitrateKbps
    self.minimumFpsTarget = minimumFpsTarget
    self.keepVirtualDisplayWhilePaused = keepVirtualDisplayWhilePaused
    self.pausedVirtualDisplayTimeoutSecs = pausedVirtualDisplayTimeoutSecs
    self.lidCloseEndsStreams = lidCloseEndsStreams
    self.displayOffOnClientDisconnect = displayOffOnClientDisconnect
    self.nativePenTouch = nativePenTouch
    self.streamAudio = streamAudio
    self.addressFamily = addressFamily
    self.basePort = basePort
    self.upnp = upnp
    self.enablePairing = enablePairing
    self.enableDiscovery = enableDiscovery
    self.minLogLevel = minLogLevel
    self.audioSink = audioSink
    self.audioFormat = audioFormat
    self.highQualityAudio = highQualityAudio
    self.keepSinkDefault = keepSinkDefault
    self.vtRealtime = vtRealtime
    self.vtCoder = vtCoder
    self.vtSoftware = vtSoftware
    self.fecPercentage = fecPercentage
    self.hostAdaptivePacing = hostAdaptivePacing
    self.lanEncryptionMode = lanEncryptionMode
    self.wanEncryptionMode = wanEncryptionMode
    self.externalIP = externalIP
    self.highResolutionScrolling = highResolutionScrolling
    self.enableMouse = enableMouse
    self.enableKeyboard = enableKeyboard
    self.enableController = enableController
    self.globalPrepCmds = globalPrepCmds
    self.keepsAppOrder = keepsAppOrder
    self.historyDays = historyDays
  }

  /// Read the API's answer.
  public init(values: [String: Any]) {
    func string(_ key: String) -> String? {
      guard let value = values[key] as? String, !value.isEmpty else {
        return nil
      }
      return value
    }
    func int(_ key: String) -> Int? {
      if let n = values[key] as? Int { return n }
      if let d = values[key] as? Double { return Int(d.rounded()) }
      if let s = string(key) {
        if let n = Int(s) { return n }
        if let d = Double(s) { return Int(d.rounded()) }
      }
      return nil
    }
    hostName = string(Key.hostName)
    usbWiredStreaming = string(Key.usbWiredStreaming).map(Self.isTrue) ?? false
    streamMicrophone = string(Key.streamMicrophone).map(Self.isTrue) ?? true
    locale = string(Key.locale)
    virtualDisplayScale = int(Key.virtualDisplayScale) ?? 0
    hevcMode = int(Key.hevcMode) ?? 0
    av1Mode = int(Key.av1Mode) ?? 0
    maxBitrateKbps = int(Key.maxBitrate) ?? 0
    minimumFpsTarget = int(Key.minimumFpsTarget) ?? 20
    keepVirtualDisplayWhilePaused = string(Key.keepVirtualDisplayWhilePaused).map(Self.isTrue) ?? true
    pausedVirtualDisplayTimeoutSecs = int(Key.pausedVirtualDisplayTimeoutSecs) ?? 7200
    lidCloseEndsStreams = string(Key.lidCloseEndsStreams).map(Self.isTrue) ?? true
    displayOffOnClientDisconnect = string(Key.displayOffOnClientDisconnect).map(Self.isTrue) ?? false
    nativePenTouch = string(Key.nativePenTouch).map(Self.isTrue) ?? true
    streamAudio = string(Key.streamAudio).map(Self.isTrue) ?? true
    addressFamily = string(Key.addressFamily) ?? "ipv4"
    basePort = int(Key.port) ?? 47989
    upnp = string(Key.upnp).map(Self.isTrue) ?? false
    enablePairing = string(Key.enablePairing).map(Self.isTrue) ?? true
    enableDiscovery = string(Key.enableDiscovery).map(Self.isTrue) ?? true
    minLogLevel = Self.normalizeLogLevel(string(Key.minLogLevel))
    audioSink = string(Key.audioSink)
    audioFormat = string(Key.audioFormat)?.lowercased() ?? "opus"
    highQualityAudio = string(Key.highQualityAudio).map(Self.isTrue) ?? false
    keepSinkDefault = string(Key.keepSinkDefault).map(Self.isTrue) ?? true
    vtRealtime = string(Key.vtRealtime).map(Self.isTrue) ?? true
    vtCoder = string(Key.vtCoder)?.lowercased() ?? "auto"
    vtSoftware = string(Key.vtSoftware)?.lowercased() ?? "auto"
    fecPercentage = int(Key.fecPercentage) ?? 20
    hostAdaptivePacing = string(Key.hostAdaptivePacing).map(Self.isTrue) ?? false
    lanEncryptionMode = int(Key.lanEncryptionMode) ?? 0
    wanEncryptionMode = int(Key.wanEncryptionMode) ?? 1
    externalIP = string(Key.externalIP)
    highResolutionScrolling = string(Key.highResolutionScrolling).map(Self.isTrue) ?? true
    enableMouse = string(Key.mouse).map(Self.isTrue) ?? true
    enableKeyboard = string(Key.keyboard).map(Self.isTrue) ?? true
    enableController = string(Key.controller).map(Self.isTrue) ?? true
    globalPrepCmds = AppPrepCommand.decodeList(string(Key.globalPrepCmds))
    keepsAppOrder = string(Key.keepsAppOrder).map(Self.isTrue) ?? false
    historyDays = max(int(Key.historyDays) ?? 0, 0)
  }

  /// Normalize numeric (`"0"`–`"5"`) or named log levels into canonical strings.
  public static func normalizeLogLevel(_ raw: String?) -> String {
    guard let raw = raw?.lowercased() else { return "info" }
    switch raw {
    case "0", "verbose": return "verbose"
    case "1", "debug": return "debug"
    case "2", "info": return "info"
    case "3", "warning", "warn": return "warning"
    case "4", "error": return "error"
    case "5", "fatal": return "fatal"
    default: return "info"
    }
  }

  /// The config keys.
  public enum Key {
    public static let hostName = "sunshine_name"
    public static let usbWiredStreaming = "usb_wired_streaming_enabled"
    public static let streamMicrophone = "stream_mic"
    public static let locale = "locale"
    public static let virtualDisplayScale = "dd_virtual_display_scale"
    public static let hevcMode = "hevc_mode"
    public static let av1Mode = "av1_mode"
    public static let maxBitrate = "max_bitrate"
    public static let minimumFpsTarget = "minimum_fps_target"
    public static let keepVirtualDisplayWhilePaused = "virtual_display_keep_while_paused"
    public static let pausedVirtualDisplayTimeoutSecs = "dd_paused_virtual_display_timeout_secs"
    public static let lidCloseEndsStreams = "lid_close_ends_streams"
    public static let displayOffOnClientDisconnect = "display_off_on_client_disconnect"
    public static let nativePenTouch = "native_pen_touch"
    public static let streamAudio = "stream_audio"
    public static let addressFamily = "address_family"
    public static let port = "port"
    public static let upnp = "upnp"
    public static let enablePairing = "enable_pairing"
    public static let enableDiscovery = "enable_discovery"
    public static let minLogLevel = "min_log_level"
    public static let audioSink = "audio_sink"
    public static let audioFormat = "audio_format"
    public static let highQualityAudio = "high_quality_audio"
    public static let keepSinkDefault = "keep_sink_default"
    public static let vtRealtime = "vt_realtime"
    public static let vtCoder = "vt_coder"
    public static let vtSoftware = "vt_software"
    public static let fecPercentage = "fec_percentage"
    public static let hostAdaptivePacing = "host_adaptive_pacing"
    public static let lanEncryptionMode = "lan_encryption_mode"
    public static let wanEncryptionMode = "wan_encryption_mode"
    public static let externalIP = "external_ip"
    public static let highResolutionScrolling = "high_resolution_scrolling"
    public static let mouse = "mouse"
    public static let keyboard = "keyboard"
    public static let controller = "controller"
    public static let globalPrepCmds = "global_prep_cmd"
    public static let keepsAppOrder = "legacy_ordering"
    public static let historyDays = "session_history_ttl_days"
  }

  /// Valid range for `port` matching `src/config.cpp`.
  public static let validPortRange = 1029...65514

  /// How the service reads a boolean setting (`config::to_bool`, case-insensitive).
  public static func isTrue(_ value: String) -> Bool {
    let lower = value.lowercased()
    return ["true", "yes", "enable", "enabled", "on"].contains(lower) || lower.contains("1")
  }

  /// How the app writes a boolean setting, matching `sunshine.conf`.
  public static func string(for value: Bool) -> String {
    value ? "enabled" : "disabled"
  }
}

/// What changing settings did, from PATCH /api/config.
public struct ConfigChange: Decodable, Equatable, Sendable {
  /// Applied right away.
  public var appliedNow: Bool
  /// Applied once the streams in progress end.
  public var deferred: Bool
  /// Applied only after the service restarts.
  public var restartRequired: Bool

  public init(appliedNow: Bool = false, deferred: Bool = false, restartRequired: Bool = false) {
    self.appliedNow = appliedNow
    self.deferred = deferred
    self.restartRequired = restartRequired
  }

  public init(from decoder: any Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    appliedNow = try c.decodeIfPresent(Bool.self, forKey: .appliedNow) ?? false
    deferred = try c.decodeIfPresent(Bool.self, forKey: .deferred) ?? false
    restartRequired = try c.decodeIfPresent(Bool.self, forKey: .restartRequired) ?? false
  }

  enum CodingKeys: String, CodingKey {
    case appliedNow, deferred, restartRequired
  }
}

/// The list wrappers the API answers with.
struct SessionList<Session: Decodable>: Decodable {
  var sessions: [Session]
}

public struct ClientList: Decodable, Sendable {
  public var namedCerts: [PairedClient]
  /// Whether all devices have the same options, or nil for a service that can't share them.
  public var sharedOptions: Bool?
}

struct AppList: Decodable {
  var apps: [AppEntry]
}

struct StatusResponse: Decodable {
  var status: Bool
}

extension APIClient {
  /// Whether streams run, and which app.
  public func sessionStatus() async throws -> SessionStatus {
    try await get("api/session/status")
  }

  /// The streams in progress.
  public func activeSessions() async throws -> [ActiveSession] {
    try await get("api/history/sessions/active", as: SessionList<ActiveSession>.self).sessions
  }

  /// Historical samples for one session: the last hour's, or with `full` every one the service kept.
  public func sessionDetail(uuid: String, full: Bool = false) async throws -> SessionDetail {
    try await get("api/history/sessions/\(uuid)", query: full ? [URLQueryItem(name: "full", value: "1")] : [])
  }

  /// The latest streams, newest first. Optionally filtered to one paired device by `clientUUID`.
  /// - Parameter offset: How many of the latest to skip.
  public func recentSessions(limit: Int, offset: Int = 0, clientUUID: String? = nil) async throws -> [SessionSummary] {
    var query = [URLQueryItem(name: "limit", value: String(limit))]
    if offset > 0 {
      query.append(URLQueryItem(name: "offset", value: String(offset)))
    }
    if let clientUUID, !clientUUID.isEmpty {
      query.append(URLQueryItem(name: "client_uuid", value: clientUUID))
    }
    return try await get("api/history/sessions", query: query,
                         as: SessionList<SessionSummary>.self).sessions
  }

  /// The paired devices.
  public func pairedClients() async throws -> [PairedClient] {
    try await clientList().namedCerts
  }

  /// The paired devices, and whether they share their options.
  public func clientList() async throws -> ClientList {
    try await get("api/clients/list")
  }

  /// Give every paired device the options of one, or let each have its own again.
  public func setSharedClientOptions(_ shared: Bool, from clientUUID: String) async throws -> Bool {
    let data = try await post("api/clients/shared-options", json: ["shared": shared, "uuid": clientUUID])
    guard let resp = try? JSONDecoder().decode(StatusResponse.self, from: data) else {
      throw APIError.malformed
    }
    return resp.status
  }

  /// Configured apps in `apps.json`.
  public func apps() async throws -> [AppEntry] {
    try await get("api/apps", as: AppList.self).apps
  }

  /// macOS privacy permissions as seen by the streaming service.
  public func macosPermissions() async throws -> MacOSPermissions {
    try await get("api/macos/permissions")
  }

  /// The settings the app shows.
  public func config() async throws -> ServiceConfig {
    ServiceConfig(values: try await getObject("api/config"))
  }

  /// Change settings. A value is written as is; the service reads booleans as "enabled" or "disabled".
  public func setConfig(_ values: [String: String]) async throws -> ConfigChange {
    let data = try await patch("api/config", json: values)
    do {
      return try JSONDecoder().decode(ConfigChange.self, from: data)
    } catch {
      throw APIError.malformed
    }
  }

  /// End a device's stream.
  public func disconnect(clientUUID: String) async throws {
    try await post("api/clients/disconnect", json: ["uuid": clientUUID])
  }

  /// Terminate the currently running/paused app (releases a paused virtual display).
  public func closeApp() async throws {
    try await post("api/apps/close")
  }

  /// Pair a waiting client with its 4-digit PIN and name.
  public func pair(pin: String, name: String) async throws -> Bool {
    let data = try await post("api/pin", json: ["pin": pin, "name": name])
    guard let resp = try? JSONDecoder().decode(StatusResponse.self, from: data) else {
      throw APIError.malformed
    }
    return resp.status
  }

  /// Unpair a paired device by UUID.
  public func unpair(clientUUID: String) async throws -> Bool {
    let data = try await post("api/clients/unpair", json: ["uuid": clientUUID])
    guard let resp = try? JSONDecoder().decode(StatusResponse.self, from: data) else {
      throw APIError.malformed
    }
    return resp.status
  }

  /// Update a paired device with its complete non-destructive record.
  public func updateClient(_ client: PairedClient) async throws -> Bool {
    let data = try await post("api/clients/update", json: client.updatePayload())
    guard let resp = try? JSONDecoder().decode(StatusResponse.self, from: data) else {
      throw APIError.malformed
    }
    return resp.status
  }

  /// Recent log lines from the active log file.
  public func logs(tail: Int = 500) async throws -> String {
    try await getText("api/logs", query: [URLQueryItem(name: "tail", value: String(tail))])
  }

  /// Sanitized ZIP support bundle of recent session logs.
  public func exportLogsZip() async throws -> Data {
    try await getData("api/logs/export")
  }

  /// Live host CPU, GPU, and RAM utilization.
  public func hostStats() async throws -> HostStats {
    try await get("api/host/stats")
  }

  /// Delete one completed session from history.
  public func deleteSession(uuid: String) async throws {
    try await delete("api/history/sessions/\(uuid)")
  }

  /// Request a 3-minute one-time pairing passcode (`POST /api/otp`).
  public func requestOTP(passphrase: String, deviceName: String) async throws -> OTPResponse {
    var payload: [String: Any] = ["passphrase": passphrase]
    if !deviceName.isEmpty {
      payload["deviceName"] = deviceName
    }
    let data = try await post("api/otp", json: payload)
    do {
      return try APIDecoding.decoder.decode(OTPResponse.self, from: data)
    } catch {
      throw APIError.malformed
    }
  }

  /// Current physical monitors and saved virtual display placement rules.
  public func clientDisplayLayout() async throws -> ClientDisplayLayoutSnapshot {
    try await get("api/clients/display-layout")
  }

  /// Save updated virtual display placement rules (`PUT /api/clients/display-layout`).
  public func saveClientDisplayLayout(_ layout: DisplayLayoutDocument) async throws -> ClientDisplayLayoutSnapshot {
    let data = try await put("api/clients/display-layout", json: layout.jsonObject())
    do {
      return try APIDecoding.decoder.decode(ClientDisplayLayoutSnapshot.self, from: data)
    } catch {
      throw APIError.malformed
    }
  }

  /// Restore the default system `Desktop` entry in `apps.json`.
  public func restoreSystemDesktopApp() async throws {
    try await post("api/apps/system/desktop/restore")
  }

  /// Static host hardware model & network interface info (`GET /api/host/info`).
  public func hostInfo() async throws -> HostInfo {
    try await get("api/host/info")
  }

  /// Create (`index == nil`) or update (`index != nil`) an app entry (`POST /api/apps`).
  public func saveApp(_ app: AppEntry, index: Int?) async throws -> Bool {
    let data = try await post("api/apps", json: app.savePayload(index: index))
    guard let resp = try? JSONDecoder().decode(StatusResponse.self, from: data) else {
      throw APIError.malformed
    }
    return resp.status
  }

  /// The cover devices show for an app, as PNG data (`GET /api/apps/<uuid>/cover`).
  public func appCover(uuid: String) async throws -> Data {
    try await getData("api/apps/\(uuid)/cover")
  }

  /// Delete an app entry by UUID or configured index (`POST /api/apps/delete`).
  public func deleteApp(uuid: String?, index: Int?) async throws -> Bool {
    var payload: [String: Any] = [:]
    if let uuid, !uuid.isEmpty { payload["uuid"] = uuid }
    if let index { payload["index"] = index }
    let data = try await post("api/apps/delete", json: payload)
    guard let resp = try? JSONDecoder().decode(StatusResponse.self, from: data) else {
      throw APIError.malformed
    }
    return resp.status
  }

  /// Reorder apps by UUID array (`POST /api/apps/reorder`).
  public func reorderApps(uuids: [String]) async throws -> Bool {
    let data = try await post("api/apps/reorder", json: ["order": uuids])
    guard let resp = try? JSONDecoder().decode(StatusResponse.self, from: data) else {
      throw APIError.malformed
    }
    return resp.status
  }

  /// Unpair every paired device (`POST /api/clients/unpair-all`).
  public func unpairAllClients() async throws -> Bool {
    let data = try await post("api/clients/unpair-all")
    guard let resp = try? JSONDecoder().decode(StatusResponse.self, from: data) else {
      throw APIError.malformed
    }
    return resp.status
  }

  /// Update target bitrate for an active stream without disconnecting (`POST /api/session/bitrate`).
  public func setLiveBitrate(kbps: Int, clientUUID: String? = nil) async throws -> BitrateUpdateResult {
    var payload: [String: Any] = ["bitrate_kbps": kbps]
    if let clientUUID, !clientUUID.isEmpty {
      payload["client_uuid"] = clientUUID
    }
    let data = try await post("api/session/bitrate", json: payload)
    do {
      return try APIDecoding.decoder.decode(BitrateUpdateResult.self, from: data)
    } catch {
      throw APIError.malformed
    }
  }

  /// Force a fresh IDR keyframe across active streams (`POST /api/session/idr`).
  public func requestKeyframe() async throws {
    try await post("api/session/idr")
  }

  /// Check update status (`GET /api/updates/status`). Pass `force: true` to trigger a fresh check.
  public func updateStatus(force: Bool = false) async throws -> UpdateStatus {
    let query = force ? [URLQueryItem(name: "force", value: "1")] : []
    return try await get("api/updates/status", query: query)
  }
}
