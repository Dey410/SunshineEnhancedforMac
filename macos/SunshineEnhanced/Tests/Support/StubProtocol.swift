import Foundation
import HostKit

/// Answers requests in place of the service: each test registers a handler under its own host.
public final class StubProtocol: URLProtocol, @unchecked Sendable {
  public struct Reply: Sendable {
    public var status: Int
    public var data: Data

    public init(status: Int = 200, body: String) {
      self.init(status: status, data: Data(body.utf8))
    }

    /// A reply that isn't text, such as a picture.
    public init(status: Int = 200, data: Data) {
      self.status = status
      self.data = data
    }
  }

  public typealias Handler = @Sendable (URLRequest, Data) -> Reply

  private static let lock = NSLock()
  nonisolated(unsafe) private static var handlers: [String: Handler] = [:]

  /// A client whose requests go to a handler.
  public static func client(_ handler: @escaping Handler) -> APIClient {
    let host = "\(UUID().uuidString.lowercased()).test"
    lock.withLock { handlers[host] = handler }
    let endpoint = APIEndpoint(baseURL: URL(string: "https://\(host):47990")!, token: "tok", certSHA256: "AB")
    return APIClient(endpoint: endpoint, protocolClasses: [StubProtocol.self])
  }

  override public class func canInit(with request: URLRequest) -> Bool { true }
  override public class func canonicalRequest(for request: URLRequest) -> URLRequest { request }

  override public func startLoading() {
    let handler = Self.lock.withLock { Self.handlers[request.url?.host ?? ""] }
    guard let handler, let url = request.url else {
      client?.urlProtocol(self, didFailWithError: URLError(.cannotFindHost))
      return
    }
    let reply = handler(request, Self.body(of: request))
    let response = HTTPURLResponse(url: url, statusCode: reply.status, httpVersion: "HTTP/1.1", headerFields: nil)!
    client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
    client?.urlProtocol(self, didLoad: reply.data)
    client?.urlProtocolDidFinishLoading(self)
  }

  override public func stopLoading() {}

  private static func body(of request: URLRequest) -> Data {
    if let body = request.httpBody {
      return body
    }
    guard let stream = request.httpBodyStream else {
      return Data()
    }
    stream.open()
    defer { stream.close() }
    var data = Data()
    var buffer = [UInt8](repeating: 0, count: 1024)
    while stream.hasBytesAvailable {
      let count = stream.read(&buffer, maxLength: buffer.count)
      if count <= 0 {
        break
      }
      data.append(buffer, count: count)
    }
    return data
  }
}

/// What a handler saw, for checking after the call.
public final class Seen: @unchecked Sendable {
  public init() {}

  private let lock = NSLock()
  private var stored: (URLRequest, Data)?

  public func record(_ request: URLRequest, _ body: Data) {
    lock.withLock { stored = (request, body) }
  }

  public var request: URLRequest? { lock.withLock { stored?.0 } }
  public var body: Data? { lock.withLock { stored?.1 } }
}
