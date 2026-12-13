import Foundation
import UserNotifications

/// Tells the user, with a system notification, that a device asked to pair, that streaming started
/// or ended, or that a stream timer finished. Clicking the notification opens the relevant window.
@MainActor
public final class PairingNotifier {
  /// The identifier of the pairing notification, which a newer one replaces.
  public nonisolated static let identifier = "pairing-request"
  /// The identifier of the stream timer expiration notification.
  public nonisolated static let timerIdentifier = "stream-timer-finished"

  /// The identifier of the streaming notification: the end of a stream replaces its start.
  public nonisolated static let streamIdentifier = "stream-activity"
  /// The setting that turns streaming notifications off.
  public nonisolated static let streamNotificationsKey = "notifyStreamActivity"

  private let center: UNUserNotificationCenter?

  /// - Parameter bundle: The app; notifications need a bundle, so `swift run` gets none.
  public init(bundle: Bundle = .main) {
    center = bundle.bundleIdentifier == nil ? nil : UNUserNotificationCenter.current()
  }

  /// Post the notification, asking for permission the first time.
  public func notify() {
    post(
      identifier: Self.identifier,
      title: String(localized: "A device wants to pair"),
      body: String(localized: "Click to enter the PIN shown on the device.")
    )
  }

  /// Post a system notification when the stream countdown timer expires.
  public func notifyStreamTimerFinished(disconnected: Bool) {
    post(
      identifier: Self.timerIdentifier,
      title: String(localized: "Stream timer finished"),
      body: disconnected
        ? String(localized: "Active streams were disconnected automatically.")
        : String(localized: "Your scheduled streaming time has elapsed.")
    )
  }

  /// Post that a device started streaming or that streaming ended, unless the user turned it off.
  public func notifyStream(_ notice: StreamNotice, defaults: UserDefaults = .standard) {
    guard defaults.object(forKey: Self.streamNotificationsKey) as? Bool ?? true else {
      return
    }
    let (title, body) = Self.text(for: notice)
    // Silent: the Mac's sound goes to the device that is streaming.
    post(identifier: Self.streamIdentifier, title: title, body: body, sound: nil)
  }

  /// What a streaming notification says.
  nonisolated static func text(for notice: StreamNotice) -> (title: String, body: String) {
    switch notice {
    case .started(let device, let app):
      (device.isEmpty ? String(localized: "A device started streaming") : String(localized: "\(device) started streaming"),
       app.isEmpty ? "" : String(localized: "Streaming \(app)"))
    case .ended(let devices, let seconds):
      (String(localized: "Streaming ended"),
       (devices + [Formatting.duration(seconds)]).joined(separator: " · "))
    }
  }

  /// Whether the user turned this app's notifications off in System Settings.
  public static func deniedInSystemSettings() async -> Bool {
    // The notification centre exists only for an app bundle, not for `swift run` or tests.
    guard Bundle.main.bundleURL.pathExtension == "app", Bundle.main.bundleIdentifier != nil else {
      return false
    }
    // Only the answer leaves the callback: the macOS 15 SDK (Xcode 16, which CI uses) doesn't mark
    // UNNotificationSettings Sendable, so `await notificationSettings()` doesn't compile with it.
    return await withCheckedContinuation { continuation in
      UNUserNotificationCenter.current().getNotificationSettings { settings in
        continuation.resume(returning: settings.authorizationStatus == .denied)
      }
    }
  }

  /// Remove the notification once the device paired.
  public func clear() {
    center?.removeDeliveredNotifications(withIdentifiers: [Self.identifier])
  }

  private func post(identifier: String, title: String, body: String, sound: UNNotificationSound? = .default) {
    guard let center else {
      return
    }
    let content = UNMutableNotificationContent()
    content.title = title
    content.body = body
    content.sound = sound
    let request = UNNotificationRequest(identifier: identifier, content: content, trigger: nil)
    Task {
      guard (try? await center.requestAuthorization(options: [.alert, .sound])) == true else {
        return
      }
      try? await center.add(request)
    }
  }
}
