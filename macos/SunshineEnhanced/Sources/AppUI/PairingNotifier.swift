import Foundation
import UserNotifications

/// Tells the user, with a system notification, that a device asked to pair or a stream timer
/// finished. Clicking the notification opens the relevant window.
@MainActor
public final class PairingNotifier {
  /// The identifier of the pairing notification, which a newer one replaces.
  public nonisolated static let identifier = "pairing-request"
  /// The identifier of the stream timer expiration notification.
  public nonisolated static let timerIdentifier = "stream-timer-finished"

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

  /// Remove the notification once the device paired.
  public func clear() {
    center?.removeDeliveredNotifications(withIdentifiers: [Self.identifier])
  }

  private func post(identifier: String, title: String, body: String) {
    guard let center else {
      return
    }
    let content = UNMutableNotificationContent()
    content.title = title
    content.body = body
    content.sound = .default
    let request = UNNotificationRequest(identifier: identifier, content: content, trigger: nil)
    Task {
      guard (try? await center.requestAuthorization(options: [.alert, .sound])) == true else {
        return
      }
      try? await center.add(request)
    }
  }
}
