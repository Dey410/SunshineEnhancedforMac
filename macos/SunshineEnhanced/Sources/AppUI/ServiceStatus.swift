import Foundation
import HostKit

/// Where the service is, as the app shows it.
public enum ServicePhase: Equatable, Sendable {
  case starting
  case running
  case stopping
  case stopped
  /// It kept quitting, so the app left it stopped.
  case failed(ServiceExit)
  /// Its program is missing or can't run.
  case missing
  /// The app is attached to a service it didn't start, and that service doesn't answer.
  case unreachable

  /// The phase for a supervisor state.
  public init(_ state: ServiceSupervisor.State) {
    switch state {
    case .starting: self = .starting
    case .running: self = .running
    case .stopping: self = .stopping
    case .stopped: self = .stopped
    case .failed(let exit): self = .failed(exit)
    case .unavailable: self = .missing
    }
  }

  /// Whether the service is on or turning on, which is what the menu bar switch shows.
  public var isOn: Bool {
    self == .starting || self == .running
  }

  /// Whether it is between states, when starting or stopping it again would only queue up.
  public var isBusy: Bool {
    self == .starting || self == .stopping
  }
}

extension AppModel {
  /// The one line that says how this Mac is doing, on Home and in the menu bar panel: "Ready to
  /// Connect" only when a paired device could start a stream now.
  var readiness: (text: String, tone: StatusSummary.Tone) {
    let summary = summary
    switch summary.tone {
    case .streaming:
      return (String(localized: "Streaming"), .streaming)
    case .running where hostLoaded && permissions.screenRecording == .granted && !clients.isEmpty:
      return (String(localized: "Ready to Connect"), .running)
    case .running where permissions.screenRecording == .denied:
      return (String(localized: "Screen recording required"), .busy)
    default:
      return (summary.short, summary.tone)
    }
  }
}

/// What the app says about the service: in the toolbar, on Home and in the menu bar.
public struct StatusSummary: Equatable, Sendable {
  /// The colour and icon family.
  public enum Tone: Equatable, Sendable {
    case running, streaming, paused, busy, stopped, problem
  }

  public var tone: Tone
  /// One line, such as 「已就绪」 or 「正在串流到 iPad」.
  public var title: String
  /// What that means for the user.
  public var detail: String
  /// A short form for the toolbar.
  public var short: String

  /// - Parameters:
  ///   - phase: Where the service is.
  ///   - streams: The streams in progress.
  ///   - sessionStatus: Optional session status used to detect a paused virtual display.
  public init(phase: ServicePhase, streams: [ActiveSession], sessionStatus: SessionStatus = SessionStatus()) {
    switch phase {
    case .running where !streams.isEmpty:
      tone = .streaming
      let names = Set(streams.map(\.clientName))
      if streams.count == 1, let name = names.first, !name.isEmpty {
        title = String(localized: "Streaming to \(name)")
      } else {
        title = String(localized: "Streaming to \(streams.count) devices")
      }
      detail = String(localized: "Active stream in progress.")
      short = title
    case .running where sessionStatus.paused:
      tone = .paused
      title = String(localized: "Session paused")
      detail = String(localized: "Client is in the background; virtual display is kept alive.")
      short = String(localized: "Paused")
    case .running:
      tone = .running
      title = String(localized: "Service running")
      detail = String(localized: "iPads can connect to this Mac in VoidLink.")
      short = String(localized: "Running")
    case .starting:
      tone = .busy
      title = String(localized: "Starting service…")
      detail = String(localized: "iPads can connect in a moment.")
      short = String(localized: "Starting…")
    case .stopping:
      tone = .busy
      title = String(localized: "Stopping service…")
      detail = String(localized: "Streams in progress end.")
      short = String(localized: "Stopping…")
    case .stopped:
      tone = .stopped
      title = String(localized: "Service stopped")
      detail = String(localized: "Start it so iPads can find this Mac.")
      short = String(localized: "Stopped")
    case .failed(let exit):
      tone = .problem
      title = String(localized: "Service keeps quitting")
      detail = String(localized: "It quit again right after restarting (\(Self.describe(exit))). Check the log, then start it again.")
      short = String(localized: "Quit unexpectedly")
    case .missing:
      tone = .problem
      title = String(localized: "Service can't start")
      detail = String(localized: "The service program is missing or can't run. Reinstall the app.")
      short = String(localized: "Can't start")
    case .unreachable:
      tone = .problem
      title = String(localized: "Can't reach the service")
      detail = String(localized: "The service this app is attached to doesn't answer.")
      short = String(localized: "Not connected")
    }
  }

  /// How the service ended, in a few words.
  static func describe(_ exit: ServiceExit) -> String {
    switch exit {
    case .exited(let code):
      String(localized: "exit code \(Int(code))")
    case .signaled(let signal):
      String(localized: "signal \(Int(signal))")
    case .restartRequested:
      String(localized: "restart")
    }
  }

  /// The menu bar icon.
  public var menuBarSymbol: String {
    switch tone {
    case .running: "sun.max"
    case .streaming: "sun.max.fill"
    case .paused: "sun.haze.fill"
    case .busy: "sun.haze"
    case .stopped: "sun.min"
    case .problem: "sun.max.trianglebadge.exclamationmark"
    }
  }
}
