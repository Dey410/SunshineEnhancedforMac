import Foundation
import HostKit
import Observation

/// A tab of the Settings window (`⌘,`), consolidated to 5 focused macOS panes.
public enum SettingsTab: String, CaseIterable, Identifiable, Sendable {
  case general, display, audio, network, privacy

  public var id: String { rawValue }
}

/// Sub-sections under the Tools page.
public enum DiagnosticsTab: String, CaseIterable, Identifiable, Sendable {
  case doctor, toolbox, history, logs

  public var id: String { rawValue }
}

/// Action taken when the optional stream timer counts down to zero.
public enum StreamTimerAction: String, CaseIterable, Identifiable, Sendable {
  case notify, disconnect

  public var id: String { rawValue }
}

/// Everything the windows and the menu bar show, and what they can do.
///
/// It either runs the service as a child process, as the app normally does, or attaches to a
/// service that already runs, for development (see `fromEnvironment`).
@MainActor
@Observable
public final class AppModel {
  /// How the app reaches the service.
  public enum Mode: Sendable {
    /// Start the service and keep it running.
    case supervised(ServiceProcess.Launch)
    /// Use a service that already runs, with an API token it accepts.
    case attached(APIEndpoint)
  }

  /// Where the service is.
  public private(set) var phase: ServicePhase {
    didSet { updateIdleSleep() }
  }
  /// Whether this Mac stays awake when idle while the service is on, so devices can connect.
  public private(set) var keepsMacAwake: Bool
  /// Where its API answers, while it runs.
  public private(set) var endpoint: APIEndpoint?
  /// Live session summary (includes paused virtual display detection).
  public private(set) var sessionStatus = SessionStatus()
  /// The streams in progress.
  public private(set) var streams: [ActiveSession] = []
  /// Recent 60-second telemetry samples per active session UUID.
  public private(set) var samples: [String: [SessionSample]] = [:]
  /// Live host CPU / GPU / RAM stats (polled while window is visible).
  public private(set) var hostStats = HostStats()
  /// Static host hardware model & network link speed.
  public private(set) var hostInfo = HostInfo()
  /// Latest known update check result.
  public private(set) var updateStatus: UpdateStatus?
  /// Whether an on-demand update check is currently running.
  public private(set) var checkingUpdates = false
  /// The latest streams that ended, newest first.
  public private(set) var recent: [SessionSummary] = []
  /// Per-device completed session history keyed by paired client UUID.
  public private(set) var clientRecentSessions: [String: [SessionSummary]] = [:]
  /// The paired devices.
  public private(set) var clients: [PairedClient] = []
  /// Whether all paired devices have the same options, or nil while that isn't known or the service
  /// can't do it.
  public private(set) var sharesClientOptions: Bool?
  /// Configured apps from `apps.json`.
  public private(set) var apps: [AppEntry] = []
  private(set) var appsLoaded = false
  private(set) var logsLoaded = false
  private(set) var hostLoaded = false
  private(set) var hostRefreshFailed = false
  private(set) var loadingHost = false
  /// Physical monitors and saved remote virtual display placements.
  public private(set) var displayLayout = ClientDisplayLayoutSnapshot()
  /// macOS privacy permission states as reported by the service.
  public private(set) var permissions = MacOSPermissions()
  /// Virtual audio HAL driver installation states.
  public private(set) var audioDrivers = AudioDriverStatus()
  /// Parsed entries from the active log file (polled while the Logs page is visible).
  public private(set) var logEntries: [LogEntry] = []
  /// The settings the app shows, once read.
  public private(set) var config: ServiceConfig?
  /// The addresses devices reach this Mac at.
  public private(set) var addresses = HostAddresses()
  /// A setting changed that takes effect only after a restart.
  public private(set) var restartNeeded = false
  /// A setting changed during an active stream and will apply once it ends.
  public private(set) var deferredPending = false
  /// The user changed `locale` and should reopen the app to apply the new language.
  public private(set) var languageChangePending = false
  /// Whether virtual audio driver installation is currently running.
  public private(set) var installingAudioDrivers = false
  /// A device asked to pair and waits for its PIN.
  public private(set) var pairingRequested = false
  /// Something the user asked for that didn't work, until they dismiss it.
  public private(set) var notice: String?

  // Shared navigation state across Main Window, Settings Window, Menu Bar and notifications.
  public var selectedPage: Page = .home
  public var selectedDiagnosticsTab: DiagnosticsTab = .doctor
  public var selectedDeviceID: String?
  public var selectedSettingsTab: SettingsTab = .general
  public var pairingSheetPresented = false
  public var commandPalettePresented = false
  public var onboardingPresented = false

  // Session countdown timer state (Toolbox & Home).
  public private(set) var streamTimerEndsAt: Date?
  public private(set) var streamTimerRemainingSeconds = 0
  public var streamTimerAction: StreamTimerAction = .notify
  public private(set) var streamTimerExpiredNotice = false

  /// The tests open in windows of their own.
  public let testWindows = TestWindows()

  /// Whether this app can start and stop the service: not when attached to one.
  public let canControlService: Bool
  /// The Mac's name, shown when the service's config doesn't name the host.
  public let computerName: String

  /// Called when a device asks to pair, to show a notification.
  @ObservationIgnored public var onPairingRequest: (@MainActor () -> Void)?
  /// Called when a pending pairing request is resolved or dismissed, to clear its notification.
  @ObservationIgnored public var onPairingCleared: (@MainActor () -> Void)?
  /// Called when a stream countdown timer expires, to post a system notification.
  @ObservationIgnored public var onStreamTimerExpired: (@MainActor (_ disconnected: Bool) -> Void)?
  /// Called when a device starts streaming and when the last one stops, to post a notification.
  @ObservationIgnored public var onStreamActivity: (@MainActor (StreamNotice) -> Void)?
  /// Whether first-launch auto-presentation of the Setup Guide is allowed (disabled automatically under XCTest unless overridden).
  @ObservationIgnored public var autoPresentOnboardingEnabled: Bool
  /// UserDefaults store for what the app itself remembers: whether the Setup Guide was already
  /// shown once, and whether to keep the Mac awake.
  @ObservationIgnored private let onboardingDefaults: UserDefaults
  /// How often the windows refresh while they are open.
  @ObservationIgnored public var pollInterval: Duration = .seconds(2)
  /// How long a pairing request is shown when nothing answers it; the service gives up on it too.
  @ObservationIgnored public var pairingTimeout: Duration = .seconds(120)

  /// How many recent streams a device's page lists. Home shows the latest.
  public static let recentCount = 5
  /// Maximum number of samples retained per active session (~60 s at 2 s interval).
  public static let maxTelemetrySamples = 31

  @ObservationIgnored private let mode: Mode
  @ObservationIgnored private let makeClient: @Sendable (APIEndpoint) -> APIClient
  @ObservationIgnored private let readAddresses: @Sendable () -> HostAddresses
  @ObservationIgnored private let readAudioDrivers: @Sendable () -> AudioDriverStatus
  @ObservationIgnored private var supervisor: ServiceSupervisor?
  @ObservationIgnored private var client: APIClient?
  @ObservationIgnored private var visibleSurfaces = 0
  @ObservationIgnored private var logsSurfaces = 0
  @ObservationIgnored private var pollTask: Task<Void, Never>?
  @ObservationIgnored private var logsPollTask: Task<Void, Never>?
  @ObservationIgnored private var pairingTask: Task<Void, Never>?
  @ObservationIgnored private var streamTimerTask: Task<Void, Never>?
  @ObservationIgnored private var refreshing = false
  @ObservationIgnored private var pendingRefresh: Bool?
  @ObservationIgnored private var backfilledSessions: Set<String> = []
  @ObservationIgnored private var streamActivity = StreamActivityTracker()
  /// Holds off idle sleep until it is ended.
  @ObservationIgnored private var awakeActivity: NSObjectProtocol?
  /// Where the covers made in this app go.
  @ObservationIgnored private let coversFolder: URL

  /// - Parameters:
  ///   - mode: How to reach the service.
  ///   - computerName: The Mac's name.
  ///   - makeClient: Makes the API client for an endpoint; tests answer requests themselves.
  ///   - readAddresses: Reads this Mac's addresses.
  ///   - readAudioDrivers: Checks installed Core Audio HAL drivers.
  ///   - coversFolder: Where app covers are saved, or nil for `covers` beside the service's config file.
  public init(mode: Mode, computerName: String,
              makeClient: @escaping @Sendable (APIEndpoint) -> APIClient = { APIClient(endpoint: $0) },
              readAddresses: @escaping @Sendable () -> HostAddresses = HostAddresses.current,
              readAudioDrivers: @escaping @Sendable () -> AudioDriverStatus = { AudioDriverStatus.current() },
              onboardingDefaults: UserDefaults = .standard,
              autoPresentOnboardingEnabled: Bool? = nil,
              coversFolder: URL? = nil) {
    self.mode = mode
    self.computerName = computerName
    self.makeClient = makeClient
    self.readAddresses = readAddresses
    self.readAudioDrivers = readAudioDrivers
    self.onboardingDefaults = onboardingDefaults
    keepsMacAwake = onboardingDefaults.bool(forKey: Self.keepsMacAwakeKey)
    self.coversFolder = coversFolder ?? AppLanguage.serviceConfigFile(environment: ProcessInfo.processInfo.environment)
      .deletingLastPathComponent().appending(path: "covers")
    let isTesting = ProcessInfo.processInfo.environment["XCTestConfigurationFilePath"] != nil
      || NSClassFromString("XCTestCase") != nil
    self.autoPresentOnboardingEnabled = autoPresentOnboardingEnabled ?? !isTesting
    switch mode {
    case .supervised:
      canControlService = true
      phase = .stopped
    case .attached:
      canControlService = false
      phase = .starting
    }
  }

  /// The model for this launch. Set SUNSHINE_ENHANCED_ATTACH (such as https://127.0.0.1:47990),
  /// SUNSHINE_ENHANCED_TOKEN and SUNSHINE_ENHANCED_CERT_SHA256 to attach to a running service;
  /// SUNSHINE_ENHANCED_SERVICE runs another service binary than the bundle's.
  public static func fromEnvironment(_ environment: [String: String] = ProcessInfo.processInfo.environment,
                                     bundle: Bundle = .main, computerName: String) -> AppModel {
    if let attach = environment["SUNSHINE_ENHANCED_ATTACH"], let url = URL(string: attach),
       let token = environment["SUNSHINE_ENHANCED_TOKEN"], let fingerprint = environment["SUNSHINE_ENHANCED_CERT_SHA256"] {
      return AppModel(mode: .attached(APIEndpoint(baseURL: url, token: token, certSHA256: fingerprint)),
                      computerName: computerName)
    }
    let executable = environment["SUNSHINE_ENHANCED_SERVICE"].map { URL(fileURLWithPath: $0) }
      ?? bundle.bundleURL.appending(path: "Contents/MacOS/Sunshine Enhanced for Mac")
    return AppModel(mode: .supervised(.init(executable: executable, environment: serviceEnvironment(from: environment))),
                    computerName: computerName)
  }

  /// The host name devices see.
  public var hostName: String {
    config?.hostName ?? computerName
  }

  /// Whether a session is currently paused with its virtual display kept alive.
  public var isPausedSession: Bool {
    phase == .running && streams.isEmpty && sessionStatus.paused
  }

  /// What to say about the service.
  public var summary: StatusSummary {
    StatusSummary(phase: phase, streams: streams, sessionStatus: sessionStatus)
  }

  /// Open the main window on Devices and present the native pairing sheet.
  public func openPairingFlow(using opener: WindowOpener? = nil) {
    selectedPage = .devices
    pairingSheetPresented = true
    opener?.open(.main)
  }

  /// Open Settings directly on a specific tab.
  public func openSettings(tab: SettingsTab, using opener: WindowOpener? = nil) {
    selectedSettingsTab = tab
    opener?.open(.settings)
  }

  /// Jump directly to a specific paired device on the Devices page.
  public func showDevice(id: String) {
    selectedDeviceID = id
    selectedPage = .devices
  }

  /// Jump directly to a sub-tab on the Tools & Diagnostics page.
  public func openDiagnostics(_ tab: DiagnosticsTab) {
    selectedDiagnosticsTab = tab
    selectedPage = .logs
  }

  /// The paired device the stream history is narrowed to, or nil for all of them.
  public var historyDeviceID: String?

  /// Open the stream history, optionally for one paired device.
  public func openHistory(device: PairedClient? = nil) {
    historyDeviceID = device?.uuid
    openDiagnostics(.history)
  }

  static let keepsMacAwakeKey = "keepsMacAwake"

  /// Whether idle sleep is held off right now.
  var holdsOffIdleSleep: Bool { awakeActivity != nil }

  /// Keep this Mac awake while the service is on, or let it sleep as its Energy settings say.
  public func setKeepsMacAwake(_ enabled: Bool) {
    keepsMacAwake = enabled
    onboardingDefaults.set(enabled, forKey: Self.keepsMacAwakeKey)
    updateIdleSleep()
  }

  /// With the service off nothing can connect, so the Mac may sleep.
  private func updateIdleSleep() {
    let hold = keepsMacAwake && phase.isOn
    if hold, awakeActivity == nil {
      awakeActivity = ProcessInfo.processInfo.beginActivity(
        options: .idleSystemSleepDisabled, reason: "Sunshine Enhanced is keeping this Mac reachable for devices")
    } else if !hold, let activity = awakeActivity {
      ProcessInfo.processInfo.endActivity(activity)
      awakeActivity = nil
    }
  }

  public static let hasShownOnboardingKey = "hasShownOnboarding"

  /// Remember that the user has seen or dismissed the first-run Setup Guide.
  public func markOnboardingSeen() {
    onboardingDefaults.set(true, forKey: Self.hasShownOnboardingKey)
  }

  /// Automatically opens the Setup Guide once on first launch when no devices are paired yet and
  /// permissions or virtual audio drivers still need attention.
  public func maybeAutoPresentOnboarding() {
    guard autoPresentOnboardingEnabled,
          !onboardingPresented,
          !onboardingDefaults.bool(forKey: Self.hasShownOnboardingKey),
          phase == .running,
          config != nil else {
      return
    }
    let audioReady = audioDrivers.virtualSpeakerInstalled && audioDrivers.virtualMicrophoneInstalled
    if clients.isEmpty && (permissions.hasActionableIssue || !audioReady) {
      onboardingDefaults.set(true, forKey: Self.hasShownOnboardingKey)
      onboardingPresented = true
    }
  }

  /// Start a countdown timer that notifies or disconnects active streams when it finishes.
  public func startStreamTimer(minutes: Int, action: StreamTimerAction) {
    let clamped = max(1, min(minutes, 720))
    startStreamTimer(durationSeconds: clamped * 60, action: action)
  }

  /// Start a countdown timer with an explicit duration in seconds (also used by unit tests).
  func startStreamTimer(durationSeconds: Int, action: StreamTimerAction) {
    let clamped = max(1, min(durationSeconds, 720 * 60))
    streamTimerTask?.cancel()
    streamTimerAction = action
    streamTimerExpiredNotice = false
    let endsAt = Date().addingTimeInterval(TimeInterval(clamped))
    streamTimerEndsAt = endsAt
    streamTimerRemainingSeconds = clamped
    streamTimerTask = Task { [weak self] in
      while !Task.isCancelled {
        guard let self, let target = self.streamTimerEndsAt else { break }
        let left = max(0, Int(ceil(target.timeIntervalSinceNow)))
        self.streamTimerRemainingSeconds = left
        if left == 0 {
          self.streamTimerEndsAt = nil
          let chosenAction = self.streamTimerAction
          self.streamTimerExpiredNotice = true
          if chosenAction == .disconnect {
            for active in self.streams {
              await self.disconnect(active)
            }
            if self.isPausedSession {
              await self.endPausedSession()
            }
          }
          self.onStreamTimerExpired?(chosenAction == .disconnect)
          break
        }
        try? await Task.sleep(for: .milliseconds(250))
      }
    }
  }

  /// Cancel any active stream countdown timer.
  public func cancelStreamTimer() {
    streamTimerTask?.cancel()
    streamTimerTask = nil
    streamTimerEndsAt = nil
    streamTimerRemainingSeconds = 0
    streamTimerExpiredNotice = false
  }

  /// Start the service, or connect to the attached one.
  public func activate() {
    switch mode {
    case .supervised(let launch):
      guard supervisor == nil else {
        return
      }
      supervisor = ServiceSupervisor(
        launch: launch,
        onState: { [weak self] state in
          DispatchQueue.main.async { MainActor.assumeIsolated { self?.apply(state) } }
        },
        onEvent: { [weak self] event in
          DispatchQueue.main.async { MainActor.assumeIsolated { self?.handle(event) } }
        })
      supervisor?.start()
    case .attached(let endpoint):
      self.endpoint = endpoint
      client = makeClient(endpoint)
      Task { await refresh(full: true) }
    }
  }

  /// Start the service the user stopped, or that kept failing.
  public func startService() {
    restartNeeded = false
    deferredPending = false
    supervisor?.start()
  }

  /// Stop the service; it stays stopped until started again.
  public func stopService() {
    supervisor?.stop()
  }

  /// Restart the service, as a setting that needs it asks.
  public func restartService() {
    restartNeeded = false
    deferredPending = false
    if let supervisor {
      supervisor.restart()
    } else if let client {
      // Attached: the service restarts itself.
      Task {
        do {
          try await client.post("api/restart")
        } catch {
          notice = String(localized: "Couldn't restart the service.")
        }
      }
    }
  }

  /// Stop the service before the app quits.
  public func shutdown(completion: @escaping @Sendable () -> Void) {
    pollTask?.cancel()
    logsPollTask?.cancel()
    guard let supervisor else {
      completion()
      return
    }
    supervisor.stop(completion: completion)
  }

  /// A window or the menu bar panel opened: refresh now and while it stays open.
  public func surfaceAppeared() {
    visibleSurfaces += 1
    guard visibleSurfaces == 1 else {
      return
    }
    pollTask?.cancel()
    pollTask = Task { [weak self] in
      var tick = 0
      while !Task.isCancelled {
        guard let self else {
          return
        }
        // Streams every tick; history, devices, permissions and settings every half minute.
        await refresh(full: tick % 15 == 0)
        tick += 1
        try? await Task.sleep(for: pollInterval)
      }
    }
  }

  /// A window or the menu bar panel closed. With nothing open, the app stops polling and
  /// relies on the service's events to keep the menu bar icon right.
  public func surfaceDisappeared() {
    visibleSurfaces = max(visibleSurfaces - 1, 0)
    if visibleSurfaces == 0 {
      pollTask?.cancel()
      pollTask = nil
    }
  }

  /// The Logs page appeared: start polling `/api/logs` every 2 s.
  public func logsSurfaceAppeared() {
    logsSurfaces += 1
    guard logsSurfaces == 1 else {
      return
    }
    logsPollTask?.cancel()
    logsPollTask = Task { [weak self] in
      while !Task.isCancelled {
        guard let self else { return }
        await refreshLogs()
        try? await Task.sleep(for: pollInterval)
      }
    }
  }

  /// The Logs page disappeared: stop polling `/api/logs`.
  public func logsSurfaceDisappeared() {
    logsSurfaces = max(logsSurfaces - 1, 0)
    if logsSurfaces == 0 {
      logsPollTask?.cancel()
      logsPollTask = nil
    }
  }

  /// Read the service's state.
  /// - Parameter full: Also read history, devices, apps, permissions, settings and addresses.
  public func refresh(full: Bool) async {
    if refreshing {
      pendingRefresh = (pendingRefresh ?? false) || full
      return
    }
    guard let client else {
      return
    }
    refreshing = true
    loadingHost = full && !hostLoaded
    defer {
      loadingHost = false
      refreshing = false
      if let again = pendingRefresh {
        pendingRefresh = nil
        Task { await refresh(full: again) }
      }
    }
    var reachedService = false
    do {
      let streams = try await client.activeSessions()
      reachedService = true
      let status = (try? await client.sessionStatus()) ?? SessionStatus(activeSessions: streams.count)
      guard client === self.client else {
        return
      }
      self.streams = streams
      self.sessionStatus = status
      if streams.isEmpty && !status.paused {
        deferredPending = false
      }
      if let stats = try? await client.hostStats(), client === self.client {
        self.hostStats = stats
      } else if streams.isEmpty {
        self.hostStats = HostStats()
      }
      await updateTelemetry(for: streams, using: client)

      if full {
        let recent = try await client.recentSessions(limit: Self.recentCount + 1)
        let list = try await client.clientList()
        let clients = list.namedCerts
        let config = try await client.config()
        let apps = try? await client.apps()
        let perms = try? await client.macosPermissions()
        let layout = (try? await client.clientDisplayLayout()) ?? self.displayLayout
        let info = (try? await client.hostInfo()) ?? self.hostInfo
        let addresses = await Task.detached { [readAddresses] in readAddresses() }.value
        let drivers = await Task.detached { [readAudioDrivers] in readAudioDrivers() }.value
        guard client === self.client else {
          return
        }
        self.recent = Array(recent.filter { $0.endTime != nil }.prefix(Self.recentCount))
        self.clients = clients
        self.sharesClientOptions = list.sharedOptions
        if selectedDeviceID == nil || !clients.contains(where: { $0.id == selectedDeviceID }) {
          selectedDeviceID = clients.first?.id
        }
        self.config = config
        self.appsLoaded = apps != nil
        if let apps { self.apps = apps }
        self.hostLoaded = true
        self.hostRefreshFailed = perms == nil
        if let perms { self.permissions = perms }
        self.displayLayout = layout
        self.hostInfo = info
        self.addresses = addresses
        self.audioDrivers = drivers
        if let selectedID = self.selectedDeviceID, !selectedID.isEmpty,
           let perClient = try? await client.recentSessions(limit: Self.recentCount + 1, clientUUID: selectedID),
           client === self.client {
          self.clientRecentSessions[selectedID] = Array(perClient.filter { $0.endTime != nil }.prefix(Self.recentCount))
        }
      }
      if case .attached = mode {
        phase = .running
      }
    } catch {
      // Keep the last snapshot for this service. A new service resets it in apply(_:).
      if full, client === self.client {
        hostRefreshFailed = true
      }
      // A failed history or config request does not mean the service stopped answering.
      if case .attached = mode, client === self.client {
        phase = reachedService ? .running : .unreachable
      }
    }
  }

  /// Re-check macOS privacy permissions and virtual audio drivers (e.g. after returning from System Settings).
  public func refreshPermissions() async {
    let drivers = await Task.detached { [readAudioDrivers] in readAudioDrivers() }.value
    audioDrivers = drivers
    guard let client else { return }
    if let perms = try? await client.macosPermissions(), client === self.client {
      permissions = perms
    }
  }

  /// Fetch recent log lines from `/api/logs?tail=500`.
  public func refreshLogs() async {
    guard let client else { return }
    let text = try? await client.logs(tail: 500)
    guard client === self.client else { return }
    logsLoaded = text != nil
    if let text { logEntries = LogParser.parse(text) }
  }

  /// Download the sanitized ZIP diagnostics bundle from `/api/logs/export`.
  public func exportLogsZip() async -> Data? {
    guard let client else { return nil }
    do {
      return try await client.exportLogsZip()
    } catch {
      notice = String(localized: "Couldn't export the diagnostics archive.")
      return nil
    }
  }

  /// Load detailed telemetry samples and metadata for a historical session.
  public func loadSessionDetail(uuid: String) async -> SessionDetail? {
    guard let client else { return nil }
    return try? await client.sessionDetail(uuid: uuid, full: true)
  }

  /// One page of the stream history, the latest to end first.
  /// - Returns: The page, or nil when the service didn't answer.
  func sessionHistory(offset: Int, limit: Int, device: String?) async -> [SessionSummary]? {
    guard let client else { return nil }
    let page = try? await client.recentSessions(limit: limit, offset: offset, clientUUID: device)
    return client === self.client ? page : nil
  }

  /// Load recent completed streams filtered to a specific paired device UUID.
  public func loadRecentSessions(for clientUUID: String, limit: Int = AppModel.recentCount) async {
    guard let client, !clientUUID.isEmpty else { return }
    if let sessions = try? await client.recentSessions(limit: limit + 1, clientUUID: clientUUID),
       client === self.client {
      clientRecentSessions[clientUUID] = Array(sessions.filter { $0.endTime != nil }.prefix(limit))
    }
  }

  /// Recent completed sessions belonging to a paired device.
  /// Prefers per-UUID results fetched from `/api/history/sessions?client_uuid=`, falling back
  /// to legacy pre-UUID records matched by name when none are recorded under the UUID yet.
  public func recentSessions(for device: PairedClient) -> [SessionSummary] {
    if let cached = clientRecentSessions[device.uuid], !cached.isEmpty {
      return cached
    }
    return recent.filter { session in
      if !session.clientUuid.isEmpty {
        return session.clientUuid == device.uuid
      }
      return !session.clientName.isEmpty && session.clientName == device.name
    }
  }

  /// Delete a completed session from history.
  public func deleteSession(uuid: String) async -> Bool {
    guard let client else { return false }
    do {
      try await client.deleteSession(uuid: uuid)
      recent.removeAll { $0.uuid == uuid }
      for key in clientRecentSessions.keys {
        clientRecentSessions[key]?.removeAll { $0.uuid == uuid }
      }
      await refresh(full: true)
      return true
    } catch {
      notice = String(localized: "Couldn't delete the session record.")
      return false
    }
  }

  /// Request a 3-minute one-time pairing passcode (`POST /api/otp`).
  /// - Returns: `(response, nil)` on success, or `(nil, localizedError)` on failure.
  public func requestOTP(passphrase: String, deviceName: String) async -> (OTPResponse?, String?) {
    let cleanPass = passphrase.trimmingCharacters(in: .whitespacesAndNewlines)
    guard cleanPass.count >= 4 else {
      return (nil, String(localized: "Passphrase must be at least 4 characters."))
    }
    guard let client else {
      return (nil, String(localized: "Service isn't running."))
    }
    let cleanName = deviceName.trimmingCharacters(in: .whitespacesAndNewlines)
    do {
      let resp = try await client.requestOTP(passphrase: cleanPass, deviceName: cleanName)
      return (resp, nil)
    } catch {
      return (nil, String(localized: "Couldn't generate a one-time pairing code."))
    }
  }

  /// Saved virtual display edge for a paired client (defaults to `.right`).
  public func displayEdge(for clientUUID: String) -> DisplayEdge {
    displayLayout.layout.placements[clientUUID]?.edge ?? .right
  }

  /// Save where a paired client's virtual display sits relative to the primary physical display.
  public func setClientDisplayEdge(_ clientUUID: String, edge: DisplayEdge) async {
    guard let client else { return }
    guard let anchor = displayLayout.primaryPhysicalNode else {
      notice = String(localized: "No physical display found to anchor the layout.")
      return
    }
    var nextLayout = displayLayout.layout
    var placement = nextLayout.placements[clientUUID] ?? DisplayPlacement(anchorId: anchor.id, edge: edge)
    placement.anchorKind = "physical"
    placement.anchorId = anchor.id
    placement.edge = edge
    placement.preserve = nil
    placement.automaticFallback = nil
    nextLayout.placements[clientUUID] = placement
    do {
      let updated = try await client.saveClientDisplayLayout(nextLayout)
      if client === self.client {
        displayLayout = updated
      }
    } catch {
      notice = String(localized: "Couldn't save the display arrangement.")
    }
  }

  /// Restore the default system `Desktop` entry in `apps.json`.
  public func restoreSystemDesktopApp() async {
    guard let client else { return }
    do {
      try await client.restoreSystemDesktopApp()
      await refresh(full: true)
    } catch {
      notice = String(localized: "Couldn't restore the Desktop entry.")
    }
  }

  var hasSystemDesktop: Bool { apps.contains { $0.isSystemDesktop } }
  var hasExtendDesktop: Bool { apps.contains { !$0.isSystemDesktop && $0.desktopMode == "extended" } }
  var hasReplaceDesktop: Bool { apps.contains { !$0.isSystemDesktop && $0.desktopMode == "exclusive" } }

  func restoreMissingBuiltInDesktops() async {
    guard appsLoaded else { return }
    await restoreMissingBuiltInDesktops(auto: !hasSystemDesktop, extend: !hasExtendDesktop, replace: !hasReplaceDesktop)
  }

  /// Restore any missing built-in macOS Desktop entries (Auto, Extend, Replace Main).
  public func restoreMissingBuiltInDesktops(auto: Bool, extend: Bool, replace: Bool) async {
    guard let client else { return }
    let preferZh = (config?.locale ?? AppLanguage.locale.identifier).lowercased().hasPrefix("zh")
    do {
      if auto {
        try await client.restoreSystemDesktopApp()
      }
      if extend {
        let entry = AppEntry(
          name: preferZh ? "桌面 · 扩展" : "Desktop · Extend",
          imagePath: "desktop-extend.png",
          virtualDisplayLayout: "extended"
        )
        _ = try await client.saveApp(entry, index: nil)
      }
      if replace {
        let entry = AppEntry(
          name: preferZh ? "桌面 · 替换主屏" : "Desktop · Replace",
          imagePath: "desktop-replace.png",
          virtualDisplayLayout: "exclusive"
        )
        _ = try await client.saveApp(entry, index: nil)
      }
      await refresh(full: true)
    } catch {
      notice = String(localized: "Couldn't restore the Desktop entry.")
    }
  }

  /// Install the bundled virtual audio HAL drivers via a native macOS admin authorization prompt.
  public func installBundledAudioDrivers(bundleURL: URL = Bundle.main.bundleURL) async {
    guard !installingAudioDrivers else { return }
    installingAudioDrivers = true
    defer { installingAudioDrivers = false }
    let command = AudioDriverStatus.bundledInstallScript(bundleURL: bundleURL)
    let escapedForAppleScript = command
      .replacingOccurrences(of: "\\", with: "\\\\")
      .replacingOccurrences(of: "\"", with: "\\\"")
    let appleScript = "do shell script \"\(escapedForAppleScript)\" with administrator privileges"
    let errorText: String? = await Task.detached {
      var errInfo: NSDictionary?
      guard let script = NSAppleScript(source: appleScript) else {
        return "Unable to prepare installer."
      }
      _ = script.executeAndReturnError(&errInfo)
      if let errInfo {
        let code = errInfo[NSAppleScript.errorNumber] as? Int
        if code == -128 { return nil }  // User cancelled password prompt cleanly
        return (errInfo[NSAppleScript.errorMessage] as? String) ?? "Installation failed."
      }
      return nil
    }.value
    if let errorText {
      notice = errorText
    }
    await refreshPermissions()
  }

  private func updateTelemetry(for activeStreams: [ActiveSession], using client: APIClient) async {
    let activeIDs = Set(activeStreams.map(\.uuid))
    samples = samples.filter { activeIDs.contains($0.key) }
    backfilledSessions = backfilledSessions.intersection(activeIDs)

    let now = Date()
    for stream in activeStreams {
      if !backfilledSessions.contains(stream.uuid) {
        backfilledSessions.insert(stream.uuid)
        if let detail = try? await client.sessionDetail(uuid: stream.uuid), !detail.samples.isEmpty, client === self.client {
          let cutoff = now.addingTimeInterval(-62)
          let recentSamples = detail.samples.filter { $0.timestamp >= cutoff }
          let seeded = recentSamples.isEmpty ? Array(detail.samples.suffix(Self.maxTelemetrySamples)) : Array(recentSamples.suffix(Self.maxTelemetrySamples))
          samples[stream.uuid] = seeded
        }
      }
      var series = samples[stream.uuid] ?? []
      let point = SessionSample(
        timestamp: now,
        actualFps: stream.actualFps,
        actualBitrateKbps: stream.actualBitrateKbps,
        encodeLatencyMs: stream.encodeLatencyMs,
        frameIntervalJitterMs: stream.frameIntervalJitterMs,
        clientReportedLosses: stream.clientReportedLosses,
        idrRequests: stream.idrRequests,
        refInvalidations: stream.refInvalidations
      )
      if let last = series.last, now.timeIntervalSince(last.timestamp) < 0.8 {
        series[series.count - 1] = point
      } else {
        series.append(point)
      }
      if series.count > Self.maxTelemetrySamples {
        series.removeFirst(series.count - Self.maxTelemetrySamples)
      }
      samples[stream.uuid] = series
    }
  }

  /// End a stream.
  public func disconnect(_ stream: ActiveSession) async {
    guard let client else {
      return
    }
    do {
      clients = try await client.pairedClients()
      guard let uuid = Self.clientUUID(for: stream, among: clients) else {
        notice = String(localized: "Couldn't match \(stream.clientName) to a paired device. Try ending the session from Devices.")
        return
      }
      try await client.disconnect(clientUUID: uuid)
    } catch {
      notice = String(localized: "Couldn't disconnect \(stream.clientName).")
    }
    await refresh(full: true)
  }

  /// Disconnect a specific paired device directly by UUID.
  public func disconnect(client device: PairedClient) async {
    guard let client else { return }
    do {
      try await client.disconnect(clientUUID: device.uuid)
    } catch {
      notice = String(localized: "Couldn't disconnect \(device.name).")
    }
    await refresh(full: true)
  }

  /// Terminate a paused app session so its held virtual display is removed cleanly.
  public func endPausedSession() async {
    guard let client else { return }
    do {
      try await client.closeApp()
    } catch {
      notice = String(localized: "Couldn't end the paused session.")
    }
    await refresh(full: true)
  }

  /// Pair a waiting device using its 4-digit PIN and display name.
  /// - Returns: Localized error string when pairing fails, or nil on success.
  public func pair(pin: String, name: String) async -> String? {
    let digits = pin.filter(\.isNumber)
    guard digits.count == 4 else {
      return String(localized: "Enter the 4-digit PIN shown on the device.")
    }
    guard let client else {
      return String(localized: "Service isn't running.")
    }
    let cleanName = name.trimmingCharacters(in: .whitespacesAndNewlines)
    let finalName = cleanName.isEmpty ? String(localized: "New Device") : cleanName
    let previousIDs = Set(clients.map(\.uuid))
    do {
      let ok = try await client.pair(pin: digits, name: finalName)
      guard ok else {
        return String(localized: "The PIN wasn't accepted. Start pairing on the device and try again.")
      }
      acknowledgePairingRequest()
      await refresh(full: true)
      if let added = clients.first(where: { !previousIDs.contains($0.uuid) }) {
        selectedDeviceID = added.id
      }
      return nil
    } catch {
      return String(localized: "Couldn't reach the service to complete pairing.")
    }
  }

  /// Unpair a device by UUID.
  public func unpair(_ device: PairedClient) async {
    guard let client else { return }
    do {
      let ok = try await client.unpair(clientUUID: device.uuid)
      if !ok {
        notice = String(localized: "Couldn't unpair \(device.name).")
      }
    } catch {
      notice = String(localized: "Couldn't unpair \(device.name).")
    }
    await refresh(full: true)
  }

  /// Rename a paired device cleanly while preserving all other device settings.
  public func renameClient(_ device: PairedClient, to newName: String) async {
    let trimmed = newName.trimmingCharacters(in: .whitespacesAndNewlines)
    guard !trimmed.isEmpty, trimmed != device.name else { return }
    var updated = device
    updated.name = trimmed
    await saveClient(updated)
  }

  /// Set or clear a per-device UI scale override (`nil` restores global default).
  public func setClientScale(_ device: PairedClient, percent: Int?) async {
    var updated = device
    updated.virtualDisplayScaleOverride = percent
    await saveClient(updated)
  }

  /// Set or clear a per-device virtual display layout lock (`""`, `"extended"`, `"exclusive"`).
  public func setClientLayout(_ device: PairedClient, layout: String) async {
    var updated = device
    updated.virtualDisplayLayout = layout
    await saveClient(updated)
  }

  /// Toggle a permission group mask on a paired device while preserving all hidden permission bits.
  public func setClientPermission(_ device: PairedClient, mask: ClientPermissions, enabled: Bool) async {
    var updated = device
    var perms = updated.permissions
    if enabled {
      perms.formUnion(mask)
      // Ensure view & list stay granted whenever granting interactive permissions.
      perms.formUnion(.defaultNewClient)
    } else {
      perms.subtract(mask)
    }
    updated.permissions = perms
    await saveClient(updated)
  }

  /// Grant full permissions to a view-only paired device.
  public func allowAllPermissions(_ device: PairedClient) async {
    var updated = device
    updated.permissions = .all
    await saveClient(updated)
  }

  /// Temporarily enable or pause a paired device's access without unpairing it.
  public func setClientEnabled(_ device: PairedClient, enabled: Bool) async {
    var updated = device
    updated.enabled = enabled
    await saveClient(updated)
  }

  /// Allow or deny a paired device putting this Mac to sleep remotely.
  public func setClientAllowSleep(_ device: PairedClient, allowed: Bool) async {
    var updated = device
    updated.allowSleep = allowed
    await saveClient(updated)
  }

  /// Serve HDR requests from this device as 10-bit SDR instead of HDR.
  public func setClientPrefer10BitSdr(_ device: PairedClient, enabled: Bool) async {
    var updated = device
    updated.prefer10BitSdr = enabled
    await saveClient(updated)
  }

  /// Give a device's virtual display its own size and refresh rate, or nil to use those it asks for.
  public func setClientDisplayMode(_ device: PairedClient, mode: ClientDisplayMode?) async {
    var updated = device
    updated.displayModeOverride = mode
    await saveClient(updated)
  }

  /// Give every paired device `device`'s options and keep them the same from then on, or let each
  /// have its own again.
  public func setSharesClientOptions(_ shared: Bool, from device: PairedClient) async {
    guard let client else { return }
    do {
      if try await client.setSharedClientOptions(shared, from: device.uuid) {
        sharesClientOptions = shared
      } else {
        notice = String(localized: "Couldn't change whether devices share their options.")
      }
    } catch {
      notice = String(localized: "Couldn't change whether devices share their options.")
    }
    await refresh(full: true)
  }

  @discardableResult
  private func saveClient(_ updated: PairedClient) async -> Bool {
    guard let client else { return false }
    var saved = false
    do {
      saved = try await client.updateClient(updated)
      if !saved {
        notice = String(localized: "Couldn't save changes for \(updated.name).")
        return false
      }
      if let idx = clients.firstIndex(where: { $0.uuid == updated.uuid }) {
        clients[idx] = updated
      }
    } catch {
      notice = String(localized: "Couldn't save changes for \(updated.name).")
    }
    await refresh(full: true)
    return saved
  }

  /// The paired device a stream belongs to. Prefers the explicit `clientUuid` reported by the
  /// service, falling back to name matching among connected devices for older services.
  public nonisolated static func clientUUID(for stream: ActiveSession, among clients: [PairedClient]) -> String? {
    if !stream.clientUuid.isEmpty {
      return stream.clientUuid
    }
    let connected = clients.filter(\.connected)
    let named = connected.filter { $0.name == stream.clientName }
    if named.count == 1 {
      return named[0].uuid
    }
    if named.isEmpty, connected.count == 1 {
      return connected[0].uuid
    }
    return nil
  }

  /// Update the host name (`sunshine_name`). Passing empty resets to the Mac's computer name.
  public func setHostName(_ name: String) async {
    let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
    await change(ServiceConfig.Key.hostName, rawValue: trimmed) { $0.hostName = trimmed.isEmpty ? nil : trimmed }
  }

  /// Update the shared service/app language (`locale`: `""` follows macOS, `"zh"`, `"en"`).
  public func setLocale(_ locale: String) async {
    let trimmed = locale.trimmingCharacters(in: .whitespacesAndNewlines)
    await change(ServiceConfig.Key.locale, rawValue: trimmed) { $0.locale = trimmed.isEmpty ? nil : trimmed }
    if notice == nil {
      languageChangePending = true
    }
  }

  /// Update the default virtual display scale (`dd_virtual_display_scale`).
  public func setDefaultScale(_ percent: Int) async {
    await change(ServiceConfig.Key.virtualDisplayScale, rawValue: String(percent)) { $0.virtualDisplayScale = percent }
  }

  /// Update advertised HEVC/HDR mode (`hevc_mode`).
  public func setHevcMode(_ mode: Int) async {
    await change(ServiceConfig.Key.hevcMode, rawValue: String(mode)) { $0.hevcMode = mode }
  }

  /// Update advertised AV1 mode (`av1_mode`).
  public func setAv1Mode(_ mode: Int) async {
    await change(ServiceConfig.Key.av1Mode, rawValue: String(mode)) { $0.av1Mode = mode }
  }

  /// Update maximum bitrate ceiling in kbps (`max_bitrate`; 0 = unlimited).
  public func setMaxBitrateKbps(_ kbps: Int) async {
    await change(ServiceConfig.Key.maxBitrate, rawValue: String(max(0, kbps))) { $0.maxBitrateKbps = max(0, kbps) }
  }

  /// Update idle-frame timing target in FPS (`minimum_fps_target`).
  public func setMinimumFpsTarget(_ fps: Int) async {
    let clamped = max(0, min(fps, 1000))
    await change(ServiceConfig.Key.minimumFpsTarget, rawValue: String(clamped)) { $0.minimumFpsTarget = clamped }
  }

  /// Keep the virtual display alive while a stream is paused.
  public func setKeepVirtualDisplayWhilePaused(_ enabled: Bool) async {
    await change(ServiceConfig.Key.keepVirtualDisplayWhilePaused, to: enabled) { $0.keepVirtualDisplayWhilePaused = enabled }
  }

  /// Update auto-cleanup timeout for a paused virtual display in seconds (`0` = never).
  public func setPausedVirtualDisplayTimeout(_ seconds: Int) async {
    let clamped = max(0, seconds)
    await change(ServiceConfig.Key.pausedVirtualDisplayTimeoutSecs, rawValue: String(clamped)) {
      $0.pausedVirtualDisplayTimeoutSecs = clamped
    }
  }

  /// Whether closing a MacBook lid ends active streams (`lid_close_ends_streams`).
  public func setLidCloseEndsStreams(_ enabled: Bool) async {
    await change(ServiceConfig.Key.lidCloseEndsStreams, to: enabled) { $0.lidCloseEndsStreams = enabled }
  }

  /// Whether the displays turn off after a client disconnects (`display_off_on_client_disconnect`).
  public func setDisplayOffOnClientDisconnect(_ enabled: Bool) async {
    await change(ServiceConfig.Key.displayOffOnClientDisconnect, to: enabled) { $0.displayOffOnClientDisconnect = enabled }
  }

  /// Advertise pen and touch input capability (`native_pen_touch`).
  public func setNativePenTouch(_ enabled: Bool) async {
    await change(ServiceConfig.Key.nativePenTouch, to: enabled) { $0.nativePenTouch = enabled }
  }

  /// Stream Mac audio to the client (`stream_audio`).
  public func setStreamAudio(_ enabled: Bool) async {
    await change(ServiceConfig.Key.streamAudio, to: enabled) { $0.streamAudio = enabled }
  }

  /// Turn devices' microphones on or off (`stream_mic`).
  public func setStreamMicrophone(_ enabled: Bool) async {
    await change(ServiceConfig.Key.streamMicrophone, to: enabled) { $0.streamMicrophone = enabled }
  }

  /// Turn streaming over a USB cable on or off; it takes effect after a restart.
  public func setUSBWiredStreaming(_ enabled: Bool) async {
    await change(ServiceConfig.Key.usbWiredStreaming, to: enabled) { $0.usbWiredStreaming = enabled }
  }

  /// Allow IPv6 connections (`address_family = both` vs `ipv4`); takes effect after a restart.
  public func setIPv6Enabled(_ enabled: Bool) async {
    let value = enabled ? "both" : "ipv4"
    await change(ServiceConfig.Key.addressFamily, rawValue: value) { $0.addressFamily = value }
  }

  /// Automatic UPnP router port mapping (`upnp`); takes effect after a restart.
  public func setUPnP(_ enabled: Bool) async {
    await change(ServiceConfig.Key.upnp, to: enabled) { $0.upnp = enabled }
  }

  /// Allow or block new client pairing requests (`enable_pairing`).
  public func setEnablePairing(_ enabled: Bool) async {
    await change(ServiceConfig.Key.enablePairing, to: enabled) { $0.enablePairing = enabled }
  }

  /// Enable or disable Bonjour/mDNS local network discovery (`enable_discovery`).
  public func setEnableDiscovery(_ enabled: Bool) async {
    await change(ServiceConfig.Key.enableDiscovery, to: enabled) { $0.enableDiscovery = enabled }
  }

  /// Update the base streaming port (`port`); takes effect after a restart.
  public func setBasePort(_ port: Int) async {
    guard ServiceConfig.validPortRange.contains(port) else {
      notice = String(localized: "Port must be between 1029 and 65514.")
      return
    }
    await change(ServiceConfig.Key.port, rawValue: String(port)) { $0.basePort = port }
  }

  /// Update log verbosity (`min_log_level`).
  public func setMinLogLevel(_ level: String) async {
    let normalized = ServiceConfig.normalizeLogLevel(level)
    await change(ServiceConfig.Key.minLogLevel, rawValue: normalized) { $0.minLogLevel = normalized }
  }

  /// Update audio format (`opus`, `ac3`, `eac3`).
  public func setAudioFormat(_ format: String) async {
    let normalized = format.lowercased()
    await change(ServiceConfig.Key.audioFormat, rawValue: normalized) { $0.audioFormat = normalized }
  }

  /// Toggle high-quality Dolby AC-3 / E-AC-3 audio bitrate (`high_quality_audio`).
  public func setHighQualityAudio(_ enabled: Bool) async {
    await change(ServiceConfig.Key.highQualityAudio, to: enabled) { $0.highQualityAudio = enabled }
  }

  /// Toggle keeping host default audio device unchanged (`keep_sink_default`).
  public func setKeepSinkDefault(_ enabled: Bool) async {
    await change(ServiceConfig.Key.keepSinkDefault, to: enabled) { $0.keepSinkDefault = enabled }
  }

  /// Toggle VideoToolbox real-time encoding priority (`vt_realtime`).
  public func setVtRealtime(_ enabled: Bool) async {
    await change(ServiceConfig.Key.vtRealtime, to: enabled) { $0.vtRealtime = enabled }
  }

  /// Update VideoToolbox H.264 entropy coder (`vt_coder`: `"auto"`, `"cabac"`, `"cavlc"`).
  public func setVtCoder(_ coder: String) async {
    let normalized = coder.lowercased()
    await change(ServiceConfig.Key.vtCoder, rawValue: normalized) { $0.vtCoder = normalized }
  }

  /// Update VideoToolbox software encoder fallback (`vt_software`: `"auto"`, `"disabled"`, `"allowed"`, `"forced"`).
  public func setVtSoftware(_ mode: String) async {
    let normalized = mode.lowercased()
    await change(ServiceConfig.Key.vtSoftware, rawValue: normalized) { $0.vtSoftware = normalized }
  }

  /// Effective UI scale choice for a live stream (prefers the streaming device's own override, falling back to global default).
  public func currentLiveScale(for stream: ActiveSession?) -> Int {
    if let stream,
       let uuid = Self.clientUUID(for: stream, among: clients),
       let device = clients.first(where: { $0.uuid == uuid }),
       let override = device.virtualDisplayScaleOverride {
      return override < 0 ? -1 : max(override, 100)
    }
    let global = config?.virtualDisplayScale ?? 0
    return global < 0 ? -1 : max(global, 100)
  }

  /// Adjust virtual display UI scale for the streaming device (updates its per-device override when
  /// matched so global defaults and other devices stay untouched; falls back to global default).
  public func setLiveScale(_ percent: Int, for stream: ActiveSession?) async {
    if let stream,
       let uuid = Self.clientUUID(for: stream, among: clients),
       let device = clients.first(where: { $0.uuid == uuid }) {
      await setClientScale(device, percent: percent)
      return
    }
    await setDefaultScale(percent)
  }

  /// Update FEC redundancy percentage (`fec_percentage`, 0–80).
  public func setFecPercentage(_ percent: Int) async {
    let clamped = max(0, min(percent, 80))
    await change(ServiceConfig.Key.fecPercentage, rawValue: String(clamped)) { $0.fecPercentage = clamped }
  }

  /// Toggle adaptive host video packet pacing (`host_adaptive_pacing`).
  public func setHostAdaptivePacing(_ enabled: Bool) async {
    await change(ServiceConfig.Key.hostAdaptivePacing, to: enabled) { $0.hostAdaptivePacing = enabled }
  }

  /// Update LAN encryption policy (`lan_encryption_mode`: 0, 1, 2).
  public func setLanEncryptionMode(_ mode: Int) async {
    let clamped = max(0, min(mode, 2))
    await change(ServiceConfig.Key.lanEncryptionMode, rawValue: String(clamped)) { $0.lanEncryptionMode = clamped }
  }

  /// Update WAN encryption policy (`wan_encryption_mode`: 0, 1, 2).
  public func setWanEncryptionMode(_ mode: Int) async {
    let clamped = max(0, min(mode, 2))
    await change(ServiceConfig.Key.wanEncryptionMode, rawValue: String(clamped)) { $0.wanEncryptionMode = clamped }
  }

  /// Update manual external IP / hostname (`external_ip`).
  public func setExternalIP(_ value: String) async {
    let trimmed = value.trimmingCharacters(in: .whitespacesAndNewlines)
    await change(ServiceConfig.Key.externalIP, rawValue: trimmed) { $0.externalIP = trimmed.isEmpty ? nil : trimmed }
  }

  /// Toggle high-resolution scrolling passthrough (`high_resolution_scrolling`).
  public func setHighResolutionScrolling(_ enabled: Bool) async {
    await change(ServiceConfig.Key.highResolutionScrolling, to: enabled) { $0.highResolutionScrolling = enabled }
  }

  /// Toggle global client mouse input (`mouse`).
  public func setEnableMouse(_ enabled: Bool) async {
    await change(ServiceConfig.Key.mouse, to: enabled) { $0.enableMouse = enabled }
  }

  /// Toggle global client keyboard input (`keyboard`).
  public func setEnableKeyboard(_ enabled: Bool) async {
    await change(ServiceConfig.Key.keyboard, to: enabled) { $0.enableKeyboard = enabled }
  }

  /// Update the commands run before and after every app (`global_prep_cmd`).
  /// - Returns: Whether the service saved them.
  @discardableResult
  public func setGlobalPrepCommands(_ commands: [AppPrepCommand]) async -> Bool {
    let kept = commands.filter { !$0.doCmd.isEmpty || !$0.undoCmd.isEmpty }
    return await change(ServiceConfig.Key.globalPrepCmds, rawValue: AppPrepCommand.encodeList(kept)) {
      $0.globalPrepCmds = kept
    }
  }

  /// Keep ended streams for a number of days, or 0 for good (`session_history_ttl_days`). The
  /// service deletes older ones right away.
  /// - Returns: Whether the service saved it.
  public func setHistoryDays(_ days: Int) async -> Bool {
    await change(ServiceConfig.Key.historyDays, rawValue: String(days)) { $0.historyDays = days }
  }

  /// Update the commands run when a device starts and stops streaming.
  /// - Returns: Whether the service saved them.
  @discardableResult
  public func setClientCommands(_ device: PairedClient, connect: [String], disconnect: [String]) async -> Bool {
    var updated = device
    updated.doCmds = connect.map { ClientCommandEntry(cmd: $0) }
    updated.undoCmds = disconnect.map { ClientCommandEntry(cmd: $0) }
    // The service also drops them when this is off, which nothing in the app shows.
    updated.allowClientCommands = true
    return await saveClient(updated)
  }

  /// The entries that keep a device's own commands from running.
  public var appsSkippingDeviceCommands: [AppEntry] {
    apps.filter { !$0.allowClientCommands }
  }

  /// Let devices' own commands run with every app.
  /// - Returns: Whether the service saved every entry.
  @discardableResult
  public func allowDeviceCommandsInAllApps() async -> Bool {
    guard let client, appsLoaded else { return false }
    var saved = true
    for (index, app) in apps.enumerated() where !app.allowClientCommands {
      var updated = app
      updated.allowClientCommands = true
      saved = ((try? await client.saveApp(updated, index: index)) ?? false) && saved
    }
    await refresh(full: true)
    if !saved {
      notice = String(localized: "Couldn't save the app.")
    }
    return saved
  }

  /// Create or update an application in `apps.json`.
  /// - Parameters:
  ///   - app: The application.
  ///   - index: Its place in the list, or nil to add it.
  ///   - cover: A new cover for it as PNG data, or nil to keep the one `app` names.
  @discardableResult
  public func saveApp(_ app: AppEntry, index: Int?, cover: Data? = nil) async -> Bool {
    guard let client else { return false }
    let previousCover = apps.first { !app.uuid.isEmpty && $0.uuid == app.uuid }?.imagePath
    var app = app
    var newCover: URL?
    if let cover {
      // A new name each time: the service and devices tell covers apart by path.
      let file = coversFolder.appending(path: "\(AppCover.filePrefix)\(UUID().uuidString).png")
      do {
        try FileManager.default.createDirectory(at: coversFolder, withIntermediateDirectories: true)
        try cover.write(to: file, options: .atomic)
      } catch {
        notice = String(localized: "Couldn't save the cover.")
        return false
      }
      app.imagePath = file.path
      newCover = file
    }
    if (try? await client.saveApp(app, index: index)) == true {
      await refresh(full: true)
      if let previousCover, previousCover != app.imagePath {
        removeUnusedCover(previousCover)
      }
      return true
    }
    if let newCover {
      try? FileManager.default.removeItem(at: newCover)
    }
    notice = String(localized: "Couldn't save the app.")
    return false
  }

  /// The cover devices show for an app, or nil when it has none.
  public func appCover(for app: AppEntry) async -> Data? {
    guard let client, !app.uuid.isEmpty else { return nil }
    return try? await client.appCover(uuid: app.uuid)
  }

  /// Delete a cover this app made once no entry uses it. Pictures from elsewhere are never touched.
  private func removeUnusedCover(_ path: String) {
    let file = URL(fileURLWithPath: path)
    guard appsLoaded,
          file.lastPathComponent.hasPrefix(AppCover.filePrefix),
          file.deletingLastPathComponent().standardizedFileURL.path == coversFolder.standardizedFileURL.path,
          !apps.contains(where: { $0.imagePath == path })
    else {
      return
    }
    try? FileManager.default.removeItem(at: file)
  }

  /// Delete an application from `apps.json`.
  @discardableResult
  public func deleteApp(_ app: AppEntry, index: Int?) async -> Bool {
    guard let client else { return false }
    do {
      let ok = try await client.deleteApp(uuid: app.uuid.isEmpty ? nil : app.uuid, index: index)
      if ok {
        await refresh(full: true)
        // The service keeps a removed Desktop entry, cover included, to restore it later.
        if !app.isBuiltInDesktop {
          removeUnusedCover(app.imagePath)
        }
      } else {
        notice = String(localized: "Couldn't remove the app.")
      }
      return ok
    } catch {
      notice = String(localized: "Couldn't remove the app.")
      return false
    }
  }

  /// Reorder configured applications by UUID list, and have devices show them in that order.
  @discardableResult
  public func reorderApps(uuids: [String]) async -> Bool {
    guard let client else { return false }
    guard (try? await client.reorderApps(uuids: uuids)) == true else {
      notice = String(localized: "Couldn't change the order.")
      return false
    }
    // Show it now: a refresh that is already running may still bring the old order.
    let places = Dictionary(uuids.enumerated().map { ($0.element, $0.offset) }, uniquingKeysWith: { first, _ in first })
    apps = apps.enumerated().sorted {
      (places[$0.element.uuid] ?? .max, $0.offset) < (places[$1.element.uuid] ?? .max, $1.offset)
    }.map(\.element)
    var kept = true
    if config?.keepsAppOrder != true {
      kept = await change(ServiceConfig.Key.keepsAppOrder, rawValue: ServiceConfig.string(for: true)) { $0.keepsAppOrder = true }
    }
    await refresh(full: true)
    return kept
  }

  /// Unpair every paired device at once (`POST /api/clients/unpair-all`).
  @discardableResult
  public func unpairAllClients() async -> Bool {
    guard let client else { return false }
    do {
      let ok = try await client.unpairAllClients()
      if ok {
        clients = []
        sharesClientOptions = nil
        selectedDeviceID = nil
        await refresh(full: true)
      } else {
        notice = String(localized: "Couldn't unpair all devices.")
      }
      return ok
    } catch {
      notice = String(localized: "Couldn't unpair all devices.")
      return false
    }
  }

  /// Default live bitrate slider ceiling when `max_bitrate` is unlimited (`0`).
  public static let defaultLiveBitrateCeilingMbps: Double = 50

  /// Maximum target bitrate in Mbps offered by live bitrate sliders.
  /// Defaults to 50 Mbps when `max_bitrate` is unlimited (`0`), or follows `config.maxBitrateKbps`
  /// (clamped to 10...500 Mbps) while never falling below the active stream's current rate.
  public func liveBitrateCeilingMbps(for stream: ActiveSession? = nil) -> Double {
    let currentMbps: Double = {
      guard let stream else { return 0 }
      let kbps = stream.encoderBitrateKbps > 0 ? stream.encoderBitrateKbps : Int(stream.actualBitrateKbps.rounded())
      return (Double(kbps) / 1000.0).rounded()
    }()
    let configuredCap: Double = {
      guard let maxKbps = config?.maxBitrateKbps, maxKbps > 0 else { return Self.defaultLiveBitrateCeilingMbps }
      return max(10, min(500, (Double(maxKbps) / 1000.0).rounded()))
    }()
    let roundedCurrent = currentMbps > 0 ? min(500, ceil(currentMbps / 5.0) * 5.0) : 0
    return max(configuredCap, roundedCurrent)
  }

  /// Fine snapping step for live bitrate sliders based on the current ceiling.
  public nonisolated static func liveBitrateStepMbps(ceiling: Double) -> Double {
    if ceiling <= 60 { return 1 }
    if ceiling <= 150 { return 2 }
    return 5
  }

  /// Adjust the active stream's encoder bitrate live without disconnecting.
  @discardableResult
  public func setLiveBitrate(kbps: Int, for stream: ActiveSession?) async -> Int? {
    guard let client else { return nil }
    let clientUUID = stream.flatMap { Self.clientUUID(for: $0, among: clients) }
    do {
      let result = try await client.setLiveBitrate(kbps: kbps, clientUUID: clientUUID)
      if result.sessionsUpdated > 0 {
        await refresh(full: false)
        return result.appliedKbps
      }
      notice = String(localized: "Couldn't update the live stream bitrate.")
      return nil
    } catch {
      notice = String(localized: "Couldn't update the live stream bitrate.")
      return nil
    }
  }

  /// Request a fresh IDR keyframe across active streams.
  @discardableResult
  public func requestKeyframe() async -> Bool {
    guard let client else { return false }
    do {
      try await client.requestKeyframe()
      return true
    } catch {
      notice = String(localized: "Couldn't request a keyframe.")
      return false
    }
  }

  /// Check for a newer Sunshine Enhanced release via the service's updater.
  public func checkForUpdates(force: Bool = true) async {
    guard !checkingUpdates, let client else { return }
    checkingUpdates = true
    updateStatus = nil
    defer { checkingUpdates = false }
    do {
      // The service has a 20-second budget across all release pages.
      let deadline = ContinuousClock.now + .seconds(25)
      var status = try await client.updateStatus(force: force)
      while status.checking {
        try await Task.sleep(for: .milliseconds(500))
        guard ContinuousClock.now < deadline else { throw URLError(.timedOut) }
        status = try await client.updateStatus(force: false)
      }
      try Task.checkCancellation()
      // Older services can return cached candidates even when this check failed.
      if let result = status.lastCheck, result != .ok {
        status.latestRelease = nil
        status.latestPrerelease = nil
      }
      updateStatus = status
    } catch is CancellationError {
      return
    } catch {
      notice = String(localized: "Couldn't check for updates.")
    }
  }

  private func change(_ key: String, to enabled: Bool, update: (inout ServiceConfig) -> Void) async {
    await change(key, rawValue: ServiceConfig.string(for: enabled), update: update)
  }

  @discardableResult
  private func change(_ key: String, rawValue: String, update: (inout ServiceConfig) -> Void) async -> Bool {
    guard let client else {
      return false
    }
    do {
      let change = try await client.setConfig([key: rawValue])
      var config = self.config ?? ServiceConfig()
      update(&config)
      self.config = config
      if change.restartRequired {
        restartNeeded = true
      } else if change.deferred {
        deferredPending = true
      }
      return true
    } catch {
      notice = String(localized: "Couldn't change the setting.")
      return false
    }
  }

  /// The user went to answer the pairing request.
  public func acknowledgePairingRequest() {
    pairingRequested = false
    pairingTask?.cancel()
    onPairingCleared?()
  }

  /// Dismiss the non-blocking deferred-apply banner.
  public func dismissDeferred() {
    deferredPending = false
  }

  /// Surface an actionable error notice to the user.
  public func setNotice(_ message: String) {
    notice = message
  }

  /// The user read the notice.
  public func dismissNotice() {
    notice = nil
  }

  func apply(_ state: ServiceSupervisor.State) {
    hostLoaded = false
    hostRefreshFailed = false
    permissions = MacOSPermissions()
    appsLoaded = false
    logsLoaded = false
    phase = ServicePhase(state)
    if case .running(let endpoint) = state {
      self.endpoint = endpoint
      client = makeClient(endpoint)
      Task { await refresh(full: true) }
      return
    }
    // Starting again, stopping or stopped: the old endpoint is gone.
    endpoint = nil
    client = nil
    streams = []
    samples = [:]
    clientRecentSessions = [:]
    hostStats = HostStats()
    backfilledSessions = []
    streamActivity = StreamActivityTracker()
    sessionStatus = SessionStatus()
    if state == .stopped {
      restartNeeded = false
      deferredPending = false
    }
  }

  func handle(_ event: ServiceEvent) {
    if let notice = streamActivity.handle(event) {
      onStreamActivity?(notice)
    }
    switch event.kind {
    case .streamStarted, .streamStopped, .clientConnected:
      Task { await refresh(full: true) }
    case .streamPaused:
      Task { await refresh(full: false) }
    case .pinRequired:
      pairingRequested = true
      onPairingRequest?()
      pairingTask?.cancel()
      pairingTask = Task { [weak self, pairingTimeout] in
        try? await Task.sleep(for: pairingTimeout)
        if !Task.isCancelled {
          self?.pairingRequested = false
        }
      }
    case .paired:
      acknowledgePairingRequest()
      Task { await refresh(full: true) }
    case .launchError:
      if event.name.isEmpty {
        notice = String(localized: "Couldn't start the stream.")
      } else {
        notice = String(localized: "Couldn't start \(event.name).")
      }
      Task { await refresh(full: true) }
    }
  }
}
