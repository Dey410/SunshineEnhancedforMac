import Darwin
import Foundation

/// How the service process ended.
public enum ServiceExit: Equatable, Sendable {
  /// It asked to be started again, as it does for a restart from its API.
  case restartRequested
  /// It exited with this status; 0 means it quit on purpose.
  case exited(code: Int32)
  /// A signal ended it.
  case signaled(Int32)

  /// The exit status the service uses to ask for a restart (native_host::restart_exit_code).
  public static let restartExitCode: Int32 = 75

  /// Read a status from waitpid.
  public init(waitStatus: Int32) {
    let signal = waitStatus & 0x7f
    if signal == 0 {
      let code = (waitStatus >> 8) & 0xff
      self = code == Self.restartExitCode ? .restartRequested : .exited(code: code)
    } else {
      self = .signaled(signal)
    }
  }
}

/// Why the service couldn't start.
public enum ServiceProcessError: Error, Equatable {
  case alreadyRunning
  case socketPair(errno: Int32)
  case spawn(errno: Int32)
}

/// The service as a child process: started with one end of a socket pair as fd 3, which carries
/// the token to it and its messages back (see src/platform/macos/native_host.h). It also answers
/// the service's requests for the routing table, which only this app can read in full.
public final class ServiceProcess: @unchecked Sendable {
  /// What to run.
  public struct Launch: Sendable {
    public var executable: URL
    public var arguments: [String]
    /// The environment, or nil for this app's own.
    public var environment: [String: String]?

    public init(executable: URL, arguments: [String] = [], environment: [String: String]? = nil) {
      self.executable = executable
      self.arguments = arguments
      self.environment = environment
    }
  }

  /// The descriptor the service reads its socket from.
  public static let childSocketFD: Int32 = 3

  private let launch: Launch
  private let onMessage: @Sendable (ServiceMessage) -> Void
  private let onExit: @Sendable (ServiceExit) -> Void
  private let lock = NSLock()
  private var pid: pid_t = 0

  /// - Parameters:
  ///   - launch: What to run.
  ///   - onMessage: Called on a background thread for each message, in order.
  ///   - onExit: Called on a background thread once the process has ended and its last message was delivered.
  public init(launch: Launch,
              onMessage: @escaping @Sendable (ServiceMessage) -> Void,
              onExit: @escaping @Sendable (ServiceExit) -> Void) {
    self.launch = launch
    self.onMessage = onMessage
    self.onExit = onExit
  }

  /// The running process's ID, or nil.
  public var processID: pid_t? {
    lock.withLock { pid == 0 ? nil : pid }
  }

  /// Start the service and send it its token.
  public func start(token: String) throws {
    try lock.withLock {
      guard pid == 0 else {
        throw ServiceProcessError.alreadyRunning
      }
      var fds: [Int32] = [-1, -1]
      guard socketpair(AF_UNIX, SOCK_STREAM, 0, &fds) == 0 else {
        throw ServiceProcessError.socketPair(errno: errno)
      }
      let appFD = fds[0]
      // Keep both ends out of anything else this app starts.
      _ = fcntl(appFD, F_SETFD, FD_CLOEXEC)
      // A number of at least 10 can't collide with the fd 3 it is copied to.
      let childFD = fcntl(fds[1], F_DUPFD_CLOEXEC, 10)
      close(fds[1])
      var on: Int32 = 1
      _ = setsockopt(appFD, SOL_SOCKET, SO_NOSIGPIPE, &on, socklen_t(MemoryLayout<Int32>.size))

      let spawned = spawn(childFD: childFD)
      close(childFD)
      guard case .success(let newPID) = spawned else {
        close(appFD)
        if case .failure(let error) = spawned {
          throw error
        }
        return
      }
      pid = newPID
      Self.writeAll(appFD, tokenLine(token))
      watch(pid: newPID, socket: appFD)
    }
  }

  /// Ask the service to shut down, as a quit does. Its exit is reported through onExit.
  public func terminate() {
    send(signal: SIGTERM)
  }

  /// End the service at once, for when it ignores terminate().
  public func forceKill() {
    send(signal: SIGKILL)
  }

  private func send(signal number: Int32) {
    lock.withLock {
      if pid != 0 {
        _ = kill(pid, number)
      }
    }
  }

  private func spawn(childFD: Int32) -> Result<pid_t, ServiceProcessError> {
    var actions: posix_spawn_file_actions_t?
    posix_spawn_file_actions_init(&actions)
    defer { posix_spawn_file_actions_destroy(&actions) }
    // Only standard streams and the socket reach the service.
    posix_spawn_file_actions_addinherit_np(&actions, STDIN_FILENO)
    posix_spawn_file_actions_addinherit_np(&actions, STDOUT_FILENO)
    posix_spawn_file_actions_addinherit_np(&actions, STDERR_FILENO)
    posix_spawn_file_actions_adddup2(&actions, childFD, Self.childSocketFD)

    var attributes: posix_spawnattr_t?
    posix_spawnattr_init(&attributes)
    defer { posix_spawnattr_destroy(&attributes) }
    var noSignals = sigset_t()
    sigemptyset(&noSignals)
    var defaultSignals = sigset_t()
    sigemptyset(&defaultSignals)
    for number in [SIGPIPE, SIGTERM, SIGINT, SIGHUP, SIGCHLD] {
      sigaddset(&defaultSignals, number)
    }
    posix_spawnattr_setsigmask(&attributes, &noSignals)
    posix_spawnattr_setsigdefault(&attributes, &defaultSignals)
    posix_spawnattr_setflags(&attributes, Int16(POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF))

    let argv = ([launch.executable.path] + launch.arguments + ["--native-host-fd=\(Self.childSocketFD)"]).map { strdup($0) }
    defer { argv.forEach { free($0) } }
    let environment = (launch.environment ?? ProcessInfo.processInfo.environment).map { strdup("\($0.key)=\($0.value)") }
    defer { environment.forEach { free($0) } }

    var newPID: pid_t = 0
    let result = (argv + [nil]).withUnsafeBufferPointer { argvPointer in
      (environment + [nil]).withUnsafeBufferPointer { environmentPointer in
        posix_spawn(&newPID, launch.executable.path, &actions, &attributes,
                    UnsafeMutablePointer(mutating: argvPointer.baseAddress!),
                    UnsafeMutablePointer(mutating: environmentPointer.baseAddress!))
      }
    }
    return result == 0 ? .success(newPID) : .failure(.spawn(errno: result))
  }

  private func watch(pid watched: pid_t, socket: Int32) {
    let readerDone = DispatchSemaphore(value: 0)
    let onMessage = onMessage
    let reader = Thread {
      var splitter = LineSplitter()
      var buffer = [UInt8](repeating: 0, count: 4096)
      while true {
        let count = read(socket, &buffer, buffer.count)
        if count < 0 && errno == EINTR {
          continue
        }
        if count <= 0 {
          break
        }
        for line in splitter.append(Data(buffer[0..<count])) {
          if let id = routesRequestID(line: line) {
            // Only this thread writes once the token is out, so answers can't interleave.
            Self.writeAll(socket, routesLine(id: id, dump: RoutingTable.read()))
          } else if let message = ServiceMessage.decode(line: line) {
            onMessage(message)
          }
        }
      }
      readerDone.signal()
    }
    reader.name = "ServiceProcess reader"
    reader.start()

    let waiter = Thread { [weak self] in
      var status: Int32 = 0
      while waitpid(watched, &status, 0) < 0 && errno == EINTR {}
      // Deliver what the service sent before it ended, then report the end.
      if readerDone.wait(timeout: .now() + 2) == .timedOut {
        shutdown(socket, SHUT_RDWR)
        readerDone.wait()
      }
      close(socket)
      guard let self else {
        return
      }
      self.lock.withLock {
        if self.pid == watched {
          self.pid = 0
        }
      }
      self.onExit(ServiceExit(waitStatus: status))
    }
    waiter.name = "ServiceProcess waiter"
    waiter.start()
  }

  private static func writeAll(_ fd: Int32, _ text: String) {
    let bytes = Array(text.utf8)
    var written = 0
    while written < bytes.count {
      let count = bytes.withUnsafeBytes { write(fd, $0.baseAddress! + written, $0.count - written) }
      if count < 0 && errno == EINTR {
        continue
      }
      if count <= 0 {
        return  // the service is already gone; the waiter reports it
      }
      written += count
    }
  }
}

/// Counts recent crashes, so a service that keeps failing is left stopped instead of restarted forever.
public struct RestartBudget: Sendable {
  /// How far back crashes count.
  public let window: TimeInterval
  /// How many restarts the window allows.
  public let limit: Int
  private var recent: [Date] = []

  public init(window: TimeInterval = 60, limit: Int = 3) {
    self.window = window
    self.limit = limit
  }

  /// Whether another restart fits, recording it when it does.
  public mutating func spend(at now: Date) -> Bool {
    recent.removeAll { now.timeIntervalSince($0) >= window }
    guard recent.count < limit else {
      return false
    }
    recent.append(now)
    return true
  }

  /// Forget past crashes, as when the user starts the service by hand.
  public mutating func reset() {
    recent.removeAll()
  }
}

/// What to do when the service ends.
public enum SupervisorDecision: Equatable, Sendable {
  /// Start it again now.
  case restart
  /// Leave it stopped; the user asked for that, or it quit on purpose.
  case stayStopped
  /// Leave it stopped and tell the user it keeps failing.
  case giveUp(ServiceExit)
}

/// Decides what follows the service's end.
public struct SupervisorPolicy: Sendable {
  private var budget: RestartBudget

  public init(budget: RestartBudget = RestartBudget()) {
    self.budget = budget
  }

  /// - Parameters:
  ///   - exit: How it ended.
  ///   - stopRequested: Whether this app asked it to stop.
  ///   - now: The current time.
  public mutating func decide(exit: ServiceExit, stopRequested: Bool, now: Date) -> SupervisorDecision {
    if stopRequested {
      return .stayStopped
    }
    switch exit {
    case .restartRequested:
      return .restart
    case .exited(code: 0):
      return .stayStopped
    case .exited, .signaled:
      return budget.spend(at: now) ? .restart : .giveUp(exit)
    }
  }

  /// Forget past crashes.
  public mutating func reset() {
    budget.reset()
  }
}
