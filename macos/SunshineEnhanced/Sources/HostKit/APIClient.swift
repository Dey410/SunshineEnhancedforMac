import CryptoKit
import Foundation

/// Where the service's HTTPS API listens and how to prove the app may use it.
public struct APIEndpoint: Equatable, Sendable {
  /// The API's root, such as https://127.0.0.1:47990.
  public var baseURL: URL
  /// The token the service accepts from this app.
  public var token: String
  /// The SHA-256 of the certificate the service presents, in lowercase hexadecimal.
  public var certSHA256: String

  public init(baseURL: URL, token: String, certSHA256: String) {
    self.baseURL = baseURL
    self.token = token
    self.certSHA256 = certSHA256.lowercased()
  }

  /// The endpoint of a service on this Mac.
  public static func loopback(port: UInt16, token: String, certSHA256: String) -> APIEndpoint {
    APIEndpoint(baseURL: URL(string: "https://127.0.0.1:\(port)")!, token: token, certSHA256: certSHA256)
  }
}

/// Why an API call failed.
public enum APIError: Error, Equatable {
  /// The service answered with an HTTP error.
  case http(status: Int)
  /// The answer wasn't what the call expects.
  case malformed
}

/// Calls the service's HTTPS API. Trusts only the certificate the service reported, since it is
/// self-signed and the app learns its fingerprint from the service itself.
public final class APIClient: NSObject, URLSessionDelegate, @unchecked Sendable {
  public let endpoint: APIEndpoint
  private var session: URLSession!

  /// - Parameters:
  ///   - endpoint: Where the API listens.
  ///   - timeout: How long a request may take.
  ///   - protocolClasses: URL protocols to answer requests in place of the network, for tests.
  public init(endpoint: APIEndpoint, timeout: TimeInterval = 5, protocolClasses: [AnyClass]? = nil) {
    self.endpoint = endpoint
    super.init()
    let configuration = URLSessionConfiguration.ephemeral
    configuration.timeoutIntervalForRequest = timeout
    configuration.requestCachePolicy = .reloadIgnoringLocalCacheData
    configuration.httpCookieStorage = nil
    if let protocolClasses {
      configuration.protocolClasses = protocolClasses
    }
    session = URLSession(configuration: configuration, delegate: self, delegateQueue: nil)
  }

  deinit {
    session.invalidateAndCancel()
  }

  /// GET a path and decode its JSON.
  public func get<Value: Decodable>(_ path: String, query: [URLQueryItem] = [], as type: Value.Type = Value.self) async throws -> Value {
    let data = try await send(request(path, method: "GET", query: query))
    do {
      return try APIDecoding.decoder.decode(Value.self, from: data)
    } catch {
      throw APIError.malformed
    }
  }

  /// GET a path and return its JSON object.
  public func getObject(_ path: String) async throws -> [String: Any] {
    let data = try await send(request(path, method: "GET"))
    guard let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
      throw APIError.malformed
    }
    return object
  }

  /// GET a path and return its raw UTF-8 text (used by `/api/logs`).
  public func getText(_ path: String, query: [URLQueryItem] = []) async throws -> String {
    var req = request(path, method: "GET", query: query)
    req.setValue("text/plain, */*", forHTTPHeaderField: "Accept")
    let data = try await send(req)
    return String(decoding: data, as: UTF8.self)
  }

  /// GET a path and return its raw bytes (used by `/api/logs/export`).
  public func getData(_ path: String, query: [URLQueryItem] = []) async throws -> Data {
    var req = request(path, method: "GET", query: query)
    req.setValue("*/*", forHTTPHeaderField: "Accept")
    return try await send(req)
  }

  /// POST a JSON object.
  @discardableResult
  public func post(_ path: String, json: [String: Any] = [:]) async throws -> Data {
    try await send(path, method: "POST", json: json)
  }

  /// PATCH with a JSON object.
  @discardableResult
  public func patch(_ path: String, json: [String: Any]) async throws -> Data {
    try await send(path, method: "PATCH", json: json)
  }

  /// PUT a JSON object.
  @discardableResult
  public func put(_ path: String, json: [String: Any]) async throws -> Data {
    try await send(path, method: "PUT", json: json)
  }

  /// DELETE a resource.
  @discardableResult
  public func delete(_ path: String) async throws -> Data {
    try await send(request(path, method: "DELETE"))
  }

  private func send(_ path: String, method: String, json: [String: Any]) async throws -> Data {
    var request = request(path, method: method)
    request.setValue("application/json", forHTTPHeaderField: "Content-Type")
    request.httpBody = try JSONSerialization.data(withJSONObject: json)
    return try await send(request)
  }

  func request(_ path: String, method: String, query: [URLQueryItem] = []) -> URLRequest {
    var components = URLComponents(url: endpoint.baseURL.appending(path: path), resolvingAgainstBaseURL: false)!
    if !query.isEmpty {
      components.queryItems = query
    }
    var request = URLRequest(url: components.url!)
    request.httpMethod = method
    request.setValue("Bearer \(endpoint.token)", forHTTPHeaderField: "Authorization")
    request.setValue("application/json", forHTTPHeaderField: "Accept")
    return request
  }

  private func send(_ request: URLRequest) async throws -> Data {
    let (data, response) = try await session.data(for: request)
    guard let http = response as? HTTPURLResponse else {
      throw APIError.malformed
    }
    guard (200..<300).contains(http.statusCode) else {
      throw APIError.http(status: http.statusCode)
    }
    return data
  }

  public func urlSession(_ session: URLSession, didReceive challenge: URLAuthenticationChallenge) async
    -> (URLSession.AuthChallengeDisposition, URLCredential?)
  {
    guard challenge.protectionSpace.authenticationMethod == NSURLAuthenticationMethodServerTrust,
          let trust = challenge.protectionSpace.serverTrust,
          Self.leafMatches(trust, certSHA256: endpoint.certSHA256)
    else {
      return (.cancelAuthenticationChallenge, nil)
    }
    return (.useCredential, URLCredential(trust: trust))
  }

  /// Whether the certificate a server presents is the one with this fingerprint.
  public static func leafMatches(_ trust: SecTrust, certSHA256: String) -> Bool {
    guard let chain = SecTrustCopyCertificateChain(trust) as? [SecCertificate], let leaf = chain.first else {
      return false
    }
    return fingerprint(of: leaf) == certSHA256.lowercased()
  }

  /// The SHA-256 of a certificate's DER encoding, in lowercase hexadecimal.
  public static func fingerprint(of certificate: SecCertificate) -> String {
    sha256Hex(SecCertificateCopyData(certificate) as Data)
  }

  /// The SHA-256 of bytes, in lowercase hexadecimal.
  public static func sha256Hex(_ data: Data) -> String {
    SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
  }
}

/// How the API's JSON is decoded.
public enum APIDecoding {
  /// Decodes snake_case keys into camelCase properties.
  public static var decoder: JSONDecoder {
    let decoder = JSONDecoder()
    decoder.keyDecodingStrategy = .convertFromSnakeCase
    return decoder
  }
}
