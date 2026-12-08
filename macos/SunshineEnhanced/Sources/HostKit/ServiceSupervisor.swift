import Foundation

/// Keeps the service running: starts it with a fresh token, restarts it when it asks to be or
/// crashes (within a budget), and stops it when told to.
///
/// Every method may be called from any thread. Callbacks arrive on a private queue, in order.
public final class ServiceSupervisor: @unchecked Sendable {
  /// Where the service is in its life.
  public enum State: Equatable, Sendable {
    /// Not running: never started, or stopped on purpose.
    case stopped
    /// Started, or about to be restarted, and not ready yet.
    case starting
    /// Ready: its API answers at this endpoint.
    case running(APIEndpoint)
    /// Asked to stop and still shutting down.
    case stopping
    /// It kept failing, so it was left stopped.
    case failed(ServiceExit)
    /// It couldn't be started at all.
    case unavailable(ServiceProcessError)
  }

  /// How long things may take.
  public struct Timing: Sendable {
    /// The pause before restarting a service that crashed.
    public var crashRestartDelay: TimeInterval
    /// How long a stopping service gets before it is killed.
    public var stopTimeout: TimeInterval

    public init(crashRestartDelay: TimeInterval = 1, stopTimeout: TimeInterval = 10) {
      self.crashRestartDelay = crashRestartDelay
      self.stopTimeout = stopTimeout
    }
  }

  private let queue = DispatchQueue(label: "ServiceSupervisor")
  private let launch: ServiceProcess.Launch
  private let timing: Timing
  private let onState: @Sendable (State) -> Void
  private let onEvent: @Sendable (ServiceEvent) -> Void
  private var policy: SupervisorPolicy
  private var process: ServiceProcess?
  private var token = ""
  private var generation = 0
  private var stopRequested = false
  private var restartAfterStop = false
  private var pendingRestart: DispatchWorkItem?
  private var stopWaiters: [@Sendable () -> Void] = []
  private var state = State.stopped

  /// - Parameters:
  ///   - launch: How to run the service.
  ///   - budget: How many crashes are restarted.
  ///   - timing: Delays and timeouts.
  ///   - onState: Called with each new state.
  ///   - onEvent: Called with each event the service reports.
  public init(launch: ServiceProcess.Launch, budget: RestartBudget = RestartBudget(), timing: Timing = Timing(),
              onState: @escaping @Sendable (State) -> Void, onEvent: @escaping @Sendable (ServiceEvent) -> Void) {
    self.launch = launch
    self.timing = timing
    self.onState = onState
    self.onEvent = onEvent
    policy = SupervisorPolicy(budget: budget)
  }

  /// The current state.
  public var currentState: State {
    queue.sync { state }
  }

  /// Start the service, as the user does by hand: past crashes are forgotten.
  public func start() {
    queue.async { [self] in
      policy.reset()
      if process != nil {
        // Stopping: start again once it has.
        if stopRequested {
          restartAfterStop = true
        }
        return
      }
      cancelPendingRestart()
      spawn()
    }
  }

  /// Stop the service.
  /// - Parameter completion: Called once it has ended, or at once when it isn't running.
  public func stop(completion: (@Sendable () -> Void)? = nil) {
    queue.async { [self] in
      restartAfterStop = false
      if let completion {
        stopWaiters.append(completion)
      }
      guard process != nil else {
        if cancelPendingRestart() {
          set(.stopped)
        }
        finishStop()
        return
      }
      requestStop()
    }
  }

  /// Stop the service and start it again.
  public func restart() {
    queue.async { [self] in
      policy.reset()
      guard process != nil else {
        cancelPendingRestart()
        spawn()
        return
      }
      restartAfterStop = true
      requestStop()
    }
  }

  private func requestStop() {
    guard !stopRequested, let process else {
      return
    }
    stopRequested = true
    set(.stopping)
    process.terminate()
    let stopping = generation
    queue.asyncAfter(deadline: .now() + timing.stopTimeout) { [self] in
      if generation == stopping, let process = self.process {
        process.forceKill()
      }
    }
  }

  private func spawn() {
    generation += 1
    let current = generation
    token = makeToken()
    stopRequested = false
    let process = ServiceProcess(
      launch: launch,
      onMessage: { [weak self] message in
        guard let self else {
          return
        }
        queue.async { self.handle(message, generation: current) }
      },
      onExit: { [weak self] exit in
        guard let self else {
          return
        }
        queue.async { self.handle(exit, generation: current) }
      })
    do {
      try process.start(token: token)
      self.process = process
      set(.starting)
    } catch {
      set(.unavailable(error as? ServiceProcessError ?? .spawn(errno: EINVAL)))
    }
  }

  private func handle(_ message: ServiceMessage, generation from: Int) {
    guard from == generation else {
      return
    }
    switch message {
    case .ready(let port, let fingerprint):
      if !stopRequested {
        set(.running(.loopback(port: port, token: token, certSHA256: fingerprint)))
      }
    case .event(let event):
      onEvent(event)
    }
  }

  private func handle(_ exit: ServiceExit, generation from: Int) {
    guard from == generation else {
      return
    }
    process = nil
    let wasStopRequested = stopRequested
    stopRequested = false

    if restartAfterStop {
      restartAfterStop = false
      spawn()
      finishStop()
      return
    }

    switch policy.decide(exit: exit, stopRequested: wasStopRequested, now: Date()) {
    case .restart where exit == .restartRequested:
      spawn()
    case .restart:
      set(.starting)
      let work = DispatchWorkItem { [weak self] in
        guard let self else {
          return
        }
        pendingRestart = nil
        spawn()
      }
      pendingRestart = work
      queue.asyncAfter(deadline: .now() + timing.crashRestartDelay, execute: work)
    case .stayStopped:
      set(.stopped)
    case .giveUp(let exit):
      set(.failed(exit))
    }
    finishStop()
  }

  @discardableResult
  private func cancelPendingRestart() -> Bool {
    guard let pendingRestart else {
      return false
    }
    pendingRestart.cancel()
    self.pendingRestart = nil
    return true
  }

  private func finishStop() {
    let waiters = stopWaiters
    stopWaiters.removeAll()
    waiters.forEach { $0() }
  }

  private func set(_ newState: State) {
    guard newState != state else {
      return
    }
    state = newState
    onState(newState)
  }
}
