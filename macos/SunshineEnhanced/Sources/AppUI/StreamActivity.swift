import Foundation
import HostKit

/// What to tell the user about streaming.
public enum StreamNotice: Equatable, Sendable {
  /// A device started or resumed a stream.
  /// - app: What it streams, or empty when the service didn't say.
  case started(device: String, app: String)
  /// The last device stopped streaming.
  /// - devices: Every device that took part.
  case ended(devices: [String], seconds: Double)
}

/// Turns the service's events into one notice per start and one per end.
///
/// The service reports `stream_started` both when it launches an app and when the first stream
/// begins, and a pause twice, so the events themselves would notify twice. `client_connected`
/// comes exactly once for each device that launches, resumes or joins, and names it. Nothing tells
/// when one of several devices leaves, so a stream ends when the last one does.
struct StreamActivityTracker {
  private var app = ""
  private var startedAt: Date?
  private var devices: [String] = []

  mutating func handle(_ event: ServiceEvent, now: Date = Date()) -> StreamNotice? {
    switch event.kind {
    case .streamStarted:
      app = event.name
      startedAt = now
      return nil
    case .clientConnected:
      if !devices.contains(event.name) {
        devices.append(event.name)
      }
      startedAt = startedAt ?? now
      return .started(device: event.name, app: app)
    case .streamPaused, .streamStopped:
      defer {
        devices = []
        startedAt = nil
        if event.kind == .streamStopped {
          app = ""
        }
      }
      guard !devices.isEmpty else {
        return nil
      }
      return .ended(devices: devices.filter { !$0.isEmpty }, seconds: startedAt.map { now.timeIntervalSince($0) } ?? 0)
    case .pinRequired, .paired, .launchError:
      return nil
    }
  }
}
