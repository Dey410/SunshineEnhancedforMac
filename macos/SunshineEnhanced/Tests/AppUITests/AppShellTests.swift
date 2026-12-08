import AppKit
import Foundation
import HostKit
import ServiceManagement
import SwiftUI
import Testing

@testable import AppUI

@MainActor
@Suite struct ActivationPolicyTests {
  @Test func dockIconShowsWhileAWindowIsOpen() {
    var applied: [NSApplication.ActivationPolicy] = []
    let controller = ActivationPolicyController { applied.append($0) }
    #expect(!controller.hasOpenWindows)
    #expect(controller.windowToRestore == nil)

    controller.windowOpened(.main)
    controller.windowOpened(.settings)
    #expect(applied == [.regular])
    #expect(controller.windowToRestore == .settings)

    controller.windowClosed(.settings)
    #expect(controller.windowToRestore == .main)
    #expect(applied == [.regular])
    controller.windowClosed(.main)
    #expect(applied == [.regular, .accessory])
    #expect(!controller.hasOpenWindows)

    controller.windowClosed(.main)  // closing more than opened changes nothing
    #expect(applied == [.regular, .accessory])

    // Auxiliary toolbox windows keep the Dock icon active without becoming the handover restore target.
    controller.windowOpened(.auxiliary)
    #expect(applied == [.regular, .accessory, .regular])
    #expect(controller.windowToRestore == nil)
    controller.windowClosed(.auxiliary)
    #expect(applied == [.regular, .accessory, .regular, .accessory])
  }

  @Test func windowOpenerQueuesUntilItHasSwiftUIsActions() {
    let opener = WindowOpener()
    var opened: [String] = []
    opener.open(.settings)
    opener.open(.main)
    #expect(opened.isEmpty)
    opener.install(openMain: { opened.append("main") }, openSettings: { opened.append("settings") })
    #expect(opened == ["settings", "main"])
    opener.open(.main)
    #expect(opened == ["settings", "main", "main"])
  }

  @Test func viewsCountAsWindowsWhileTheyAreShown() async {
    var applied: [NSApplication.ActivationPolicy] = []
    let controller = ActivationPolicyController { applied.append($0) }
    let window = NSWindow(contentRect: CGRect(x: 0, y: 0, width: 100, height: 100), styleMask: [.titled],
                          backing: .buffered, defer: false)
    window.isReleasedWhenClosed = false
    window.contentView = NSHostingView(rootView: Text(verbatim: "Main").countsAsWindow(.main, in: controller))
    window.contentView?.layoutSubtreeIfNeeded()
    #expect(await eventually { controller.hasOpenWindows })
    window.contentView = nil
    #expect(await eventually { !controller.hasOpenWindows })
    #expect(applied == [.regular, .accessory])
  }

  @Test func pagesHaveNamesAndIcons() {
    for page in Page.allCases {
      #expect(!page.titleKey.isEmpty)
      #expect(NSImage(systemSymbolName: page.symbol, accessibilityDescription: nil) != nil)
      #expect(page.id == page.rawValue)
      _ = page.title
    }
    #expect(Set(Page.allCases.map(\.titleKey)).count == Page.allCases.count)
  }
}

@MainActor
@Suite struct InstanceCoordinatorTests {
  private let coordinator = InstanceCoordinator(bundleIdentifier: "io.github.Dey410.sunshine-enhanced.tests",
                                                executableName: "SunshineEnhanced")

  @Test func requestsAreNamedAfterTheBundle() {
    #expect(coordinator.name(of: .quit).rawValue == "io.github.Dey410.sunshine-enhanced.tests.quit")
    #expect(coordinator.name(of: .show).rawValue == "io.github.Dey410.sunshine-enhanced.tests.show")
  }

  @Test func noOtherCopyRunsDuringTests() {
    #expect(coordinator.otherInstance() == nil)
  }

  @Test(.enabled(if: !NSRunningApplication.runningApplications(withBundleIdentifier: "com.apple.finder").isEmpty))
  func findsAnotherCopyByItsExecutable() {
    let finder = NSRunningApplication.runningApplications(withBundleIdentifier: "com.apple.finder").first
    #expect(InstanceCoordinator(bundleIdentifier: "com.apple.finder", executableName: "Finder").otherInstance()
      == finder?.processIdentifier)
    // A process of the same bundle under another executable, as the service is, doesn't count.
    #expect(InstanceCoordinator(bundleIdentifier: "com.apple.finder", executableName: "Sunshine Enhanced").otherInstance()
      == nil)
  }

  @Test func requestsReachTheCopyTheyNameOnly() async {
    let receiver = InstanceCoordinator(bundleIdentifier: "io.github.Dey410.sunshine-enhanced.tests.\(UUID().uuidString)",
                                       executableName: "SunshineEnhanced")
    var quits: [pid_t] = []
    var shows: [WindowOpener.WindowKind] = []
    receiver.onQuitRequest = { quits.append($0) }
    receiver.onShowRequest = { shows.append($0) }
    receiver.startListening()
    receiver.startListening()  // a second call adds nothing

    let me = ProcessInfo.processInfo.processIdentifier
    receiver.send(.quit, to: me + 100_000)  // another process: not for this one
    receiver.send(.show, to: me, window: .settings)
    receiver.send(.quit, to: me)
    #expect(await eventually { quits.count == 1 && shows.count == 1 })
    #expect(quits == [me])
    #expect(shows == [.settings])
  }

  @Test func waitsForAProcessToEnd() async throws {
    let short = Process()
    short.executableURL = URL(fileURLWithPath: "/bin/sleep")
    short.arguments = ["0.2"]
    try short.run()
    #expect(await coordinator.waitForExit(of: short.processIdentifier, timeout: .seconds(5)))

    let long = Process()
    long.executableURL = URL(fileURLWithPath: "/bin/sleep")
    long.arguments = ["30"]
    try long.run()
    #expect(await !coordinator.waitForExit(of: long.processIdentifier, timeout: .milliseconds(200)))
    long.terminate()
    long.waitUntilExit()
  }
}

@MainActor
@Suite struct LoginItemTests {
  private func item(_ service: FakeLoginService) -> LoginItem {
    LoginItem(service: service, role: .normal) {}
  }

  @Test func launchdRefusingAnAgentThatIsOnIsNoted() {
    let service = FakeLoginService(status: .enabled)
    let item = item(service)
    #expect(!item.refusedByLaunchd)
    item.launchdDidntStartAgent()
    #expect(item.refusedByLaunchd)
    // Still on, so nothing has changed until it is registered again.
    item.refresh()
    #expect(item.refusedByLaunchd)
    #expect(service.calls.isEmpty)
  }

  @Test(arguments: [SMAppService.Status.notRegistered, .requiresApproval, .notFound])
  func anAgentThatIsntOnIsntRefused(status: SMAppService.Status) {
    let item = item(FakeLoginService(status: status))
    item.launchdDidntStartAgent()
    #expect(!item.refusedByLaunchd)
  }

  @Test func turningItOffInSystemSettingsClearsTheRefusal() {
    let service = FakeLoginService(status: .enabled)
    let item = item(service)
    item.launchdDidntStartAgent()
    service.status = .notRegistered
    item.refresh()
    #expect(!item.refusedByLaunchd)
  }

  @Test func registeringAgainGoesThroughLaunchd() {
    let service = FakeLoginService(status: .enabled)
    let item = item(service)
    #expect(item.registerAgain())
    #expect(service.calls == ["unregister", "register"])
    #expect(item.isEnabled && item.error == nil)
  }

  @Test func failedRegistrationSaysWhy() {
    let service = FakeLoginService(status: .enabled)
    service.registerError = CocoaError(.featureUnsupported)
    let item = item(service)
    #expect(!item.registerAgain())
    #expect(item.error != nil && !item.isEnabled)
  }

  @Test func registersAgainUntilLaunchdStartsTheAgent() async {
    let service = FakeLoginService(status: .enabled)
    let item = item(service)
    // launchd takes the second registration, as once Background Task Management caught up.
    let started = await item.registerUntilLaunchdStartsAgent(attempts: 3, interval: .zero) {
      service.calls.count >= 4
    }
    #expect(started)
    #expect(service.calls == ["unregister", "register", "unregister", "register"])
    #expect(!item.refusedByLaunchd)
  }

  @Test func anAgentThatStartedSlowlyIsLeftAlone() async {
    let service = FakeLoginService(status: .enabled)
    let item = item(service)
    #expect(await item.registerUntilLaunchdStartsAgent(attempts: 3, interval: .zero) { true })
    #expect(service.calls.isEmpty)
  }

  @Test func launchdThatGoesOnRefusingIsNoted() async {
    let service = FakeLoginService(status: .enabled)
    let item = item(service)
    #expect(await !item.registerUntilLaunchdStartsAgent(attempts: 2, interval: .zero) { false })
    #expect(service.calls.count == 4)
    #expect(item.refusedByLaunchd)
  }

  @Test func failedRegistrationStopsTrying() async {
    let service = FakeLoginService(status: .enabled)
    service.registerError = CocoaError(.featureUnsupported)
    let item = item(service)
    #expect(await !item.registerUntilLaunchdStartsAgent(attempts: 3, interval: .zero) { false })
    #expect(service.calls == ["unregister", "register"])
    // It is off now, so there is nothing for launchd to refuse; the error says what happened.
    #expect(!item.refusedByLaunchd && item.error != nil)
  }

  @Test func turningItOffInTheAppClearsTheRefusal() {
    let service = FakeLoginService(status: .enabled)
    let item = item(service)
    item.launchdDidntStartAgent()
    item.setEnabled(false)
    #expect(!item.refusedByLaunchd && !item.isEnabled)
  }

  @Test func turningItOnAndOffGoesThroughLaunchd() {
    let service = FakeLoginService(status: .notRegistered)
    let item = item(service)
    item.setEnabled(true)
    #expect(item.isEnabled && item.error == nil)
    item.setEnabled(false)
    #expect(!item.isEnabled)
    #expect(service.calls == ["register", "unregister"])
  }

  @Test func failedChangesSayWhy() {
    var replacements = 0
    let item = LoginItem(plistName: "io.github.Dey410.sunshine-enhanced.tests.missing.plist", role: .loginAgent) {
      replacements += 1
    }
    #expect(!item.isEnabled)
    // No such agent in this bundle, so neither change can work, and each says so.
    item.setEnabled(true)
    #expect(item.error != nil)
    #expect(!item.isEnabled)
    // Turning it off from launchd's own copy starts the copy that carries on first.
    item.setEnabled(false)
    #expect(replacements == 1)
    #expect(!item.isEnabled)
    item.refresh()
    #expect(!item.needsApproval)
  }
}

/// Reproduces how the app quits: AppKit waits for the delegate's reply in a nested run loop, in the
/// modal panel mode, inside the main-queue block that asked it to quit (as the SIGTERM handler does).
@Suite struct MainRunLoopTests {
  private final class Flags: @unchecked Sendable {
    var viaRunLoop = false
    var viaMainQueue = false
  }

  @Test func blocksRunWhileAppKitWaitsInsideAMainQueueBlock() async {
    let flags = Flags()
    await withCheckedContinuation { (finished: CheckedContinuation<Void, Never>) in
      DispatchQueue.main.async {
        DispatchQueue.global().async {
          DispatchQueue.main.async { flags.viaMainQueue = true }
          MainRunLoop.perform { flags.viaRunLoop = true }
        }
        let deadline = Date().addingTimeInterval(5)
        while !flags.viaRunLoop, Date() < deadline {
          RunLoop.main.run(mode: .modalPanel, before: Date().addingTimeInterval(0.05))
        }
        // The run loop block ran in the nested loop; the main queue's had to wait for this block.
        #expect(flags.viaRunLoop)
        #expect(!flags.viaMainQueue)
        finished.resume()
      }
    }
    #expect(await eventuallyOnMain { flags.viaMainQueue })
  }

  @MainActor
  private func eventuallyOnMain(_ condition: @escaping () -> Bool) async -> Bool {
    await eventually { condition() }
  }
}
