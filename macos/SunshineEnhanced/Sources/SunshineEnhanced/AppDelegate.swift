import AppKit
import AppUI
import HostKit
import UserNotifications
import os

/// How this copy started and what it did, for Console and `log show`.
private let log = Logger(subsystem: Bundle.main.bundleIdentifier ?? "io.github.Dey410.sunshine-enhanced", category: "app")

/// Starts the service once it is this copy's turn, stops it before quitting, and answers the
/// Dock, other copies of the app and notifications.
@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate, UNUserNotificationCenterDelegate {
  let model: AppModel
  let opener = WindowOpener()
  let windows = ActivationPolicyController()
  let loginItem: LoginItem
  private let role: LaunchRole
  private let coordinator: InstanceCoordinator
  private let notifier = PairingNotifier()
  private var signalSources: [DispatchSourceSignal] = []
  /// Waiting for launchd's copy to take over, after asking launchd to start it.
  private var deferring = false
  private var began = false
  private var quitting = false

  override init() {
    let environment = ProcessInfo.processInfo.environment
    let bundleIdentifier = Bundle.main.bundleIdentifier ?? "io.github.Dey410.sunshine-enhanced"
    let role = LaunchRole.detect(environment: environment, arguments: CommandLine.arguments,
                                 agentLabel: bundleIdentifier)
    let coordinator = InstanceCoordinator(
      bundleIdentifier: bundleIdentifier,
      executableName: Bundle.main.executableURL?.lastPathComponent ?? "SunshineEnhanced")
    self.role = role
    self.coordinator = coordinator
    model = AppModel.fromEnvironment(environment, computerName: MacModel.computerName())
    loginItem = LoginItem(plistName: "\(bundleIdentifier).plist", role: role) {
      coordinator.launchReplacement(bundleURL: Bundle.main.bundleURL)
    }
    super.init()
  }

  func applicationDidFinishLaunching(_ notification: Notification) {
    handleTerminationSignals()
    if Bundle.main.bundleIdentifier != nil {
      UNUserNotificationCenter.current().delegate = self
    }
    model.onPairingRequest = { [notifier] in notifier.notify() }
    model.onPairingCleared = { [notifier] in notifier.clear() }
    model.onStreamTimerExpired = { [notifier] disconnected in
      notifier.notifyStreamTimerFinished(disconnected: disconnected)
    }
    model.onStreamActivity = { [notifier] notice in notifier.notifyStream(notice) }
    model.testWindows.onOpen = { [windows] in windows.windowOpened(.auxiliary) }
    model.testWindows.onClose = { [windows] in windows.windowClosed(.auxiliary) }
    coordinator.onShowRequest = { [opener] window in opener.open(window) }
    coordinator.onQuitRequest = { [weak self] sender in self?.quit(for: sender) }
    coordinator.startListening()

    let decision = StartupDecision.decide(role: role, otherInstance: coordinator.otherInstance(),
                                          opensAtLogin: loginItem.isEnabled)
    log.notice("""
      Started as \(String(describing: self.role), privacy: .public): \(String(describing: decision), privacy: .public), \
      in \(Bundle.main.preferredLocalizations.first ?? "-", privacy: .public) \
      (\(Locale.current.identifier, privacy: .public))
      """)
    switch decision {
    case .run:
      begin()
    case .showOtherAndQuit(let other):
      coordinator.send(.show, to: other)
      exit(0)
    case .takeOver(let other):
      coordinator.send(.quit, to: other)
      Task {
        if await !coordinator.waitForExit(of: other, timeout: .seconds(30)) {
          kill(other, SIGTERM)
          _ = await coordinator.waitForExit(of: other, timeout: .seconds(5))
        }
        begin()
      }
    case .deferToLoginAgent:
      // launchd's copy asks this one to quit once it runs. If it never does, run here, and register
      // the agent again, since launchd refuses a reinstalled build until then.
      deferring = coordinator.kickstartLoginAgent()
      Task {
        if deferring {
          try? await Task.sleep(for: .seconds(8))
          guard deferring else {
            return
          }
          deferring = false
        }
        begin()
        await registerLoginAgentAgain()
      }
    }
  }

  /// launchd didn't start its copy, as when it refuses a reinstalled build: register it again until
  /// it does, which hands over to launchd's copy, or tell the user it still refuses.
  private func registerLoginAgentAgain() async {
    let started = await loginItem.registerUntilLaunchdStartsAgent(attempts: 3, interval: .seconds(12)) {
      [coordinator] in coordinator.otherInstance() != nil
    }
    log.notice("""
      launchd didn't start the login agent at first; after registering it again it \
      \(started ? "started" : "still didn't", privacy: .public) \
      (refused: \(self.loginItem.refusedByLaunchd, privacy: .public), \
      error: \(self.loginItem.error ?? "none", privacy: .public))
      """)
  }

  /// Run the service and, unless launchd started this copy at login, show a window.
  private func begin() {
    guard !began else {
      return
    }
    began = true
    model.activate()
    switch role {
    case .normal: opener.open(.main)
    case .replacement: opener.open(.settings)
    case .loginAgent: break
    }
  }

  /// Another copy takes over: hand it the open window and quit.
  private func quit(for other: pid_t) {
    log.notice("Quitting for the copy with process ID \(other, privacy: .public)")
    if deferring {
      deferring = false
      coordinator.send(.show, to: other, window: .main)
      exit(0)
    }
    if let window = windows.windowToRestore {
      coordinator.send(.show, to: other, window: window)
    }
    MainRunLoop.terminate()
  }

  func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
    guard !quitting else {
      return .terminateLater
    }
    quitting = true
    model.shutdown {
      MainRunLoop.perform {
        NSApp.reply(toApplicationShouldTerminate: true)
      }
    }
    return .terminateLater
  }

  func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
    log.notice("Reopened")
    opener.open(.main)
    return false
  }

  func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
    false
  }

  /// launchd stops the app with SIGTERM, as when Open at Login is turned off; Ctrl+C sends
  /// SIGINT. Both quit the normal way, which stops the service first.
  private func handleTerminationSignals() {
    for number in [SIGTERM, SIGINT] {
      signal(number, SIG_IGN)
      let source = DispatchSource.makeSignalSource(signal: number, queue: .main)
      source.setEventHandler {
        MainRunLoop.terminate()
      }
      source.resume()
      signalSources.append(source)
    }
  }

  nonisolated func userNotificationCenter(_ center: UNUserNotificationCenter,
                                          willPresent notification: UNNotification) async
    -> UNNotificationPresentationOptions
  {
    [.banner, .sound]
  }

  nonisolated func userNotificationCenter(_ center: UNUserNotificationCenter,
                                          didReceive response: UNNotificationResponse) async {
    let id = response.notification.request.identifier
    if id == PairingNotifier.identifier {
      await MainActor.run {
        model.openPairingFlow(using: opener)
        model.acknowledgePairingRequest()
      }
    } else if id == PairingNotifier.timerIdentifier || id == PairingNotifier.streamIdentifier {
      await MainActor.run {
        model.selectedPage = .home
        opener.open(.main)
      }
    }
  }
}
