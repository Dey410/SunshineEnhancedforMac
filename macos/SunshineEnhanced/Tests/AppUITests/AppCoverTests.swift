import AppKit
import HostKit
import Testing

@testable import AppUI

@MainActor
@Suite struct AppCoverTests {
  private static let pngSignature: [UInt8] = [0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A]
  private let finder = "/System/Library/CoreServices/Finder.app"

  private func temporaryFolder() throws -> URL {
    let folder = FileManager.default.temporaryDirectory.appending(path: "covers-\(UUID().uuidString)")
    try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    return folder
  }

  @Test func iconCoverIsAPortraitPNG() throws {
    let data = try #require(AppCover.png(forAppAt: finder))
    #expect(Array(data.prefix(8)) == Self.pngSignature)
    let image = try #require(NSBitmapImageRep(data: data))
    #expect(image.pixelsWide == 600 && image.pixelsHigh == 800)
    if let folder = ProcessInfo.processInfo.environment["SUNSHINE_ENHANCED_SNAPSHOTS"] {
      for path in [finder, "/Applications/Safari.app", "/System/Applications/Calculator.app", "/System/Applications/Music.app"]
        where FileManager.default.fileExists(atPath: path) {
        let name = URL(fileURLWithPath: path).deletingPathExtension().lastPathComponent
        try AppCover.png(forAppAt: path)?.write(to: URL(fileURLWithPath: folder).appending(path: "cover-\(name).png"))
      }
    }
  }

  @Test func pickedPicturesBecomeSmallPNGs() throws {
    let folder = try temporaryFolder()
    defer { try? FileManager.default.removeItem(at: folder) }
    let large = try #require(NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 3000, pixelsHigh: 4000, bitsPerSample: 8,
                                              samplesPerPixel: 3, hasAlpha: false, isPlanar: false,
                                              colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0))
    let jpeg = folder.appending(path: "picture.jpg")
    try #require(large.representation(using: .jpeg, properties: [:])).write(to: jpeg)
    let data = try #require(AppCover.png(fromImageAt: jpeg))
    #expect(Array(data.prefix(8)) == Self.pngSignature)
    let image = try #require(NSBitmapImageRep(data: data))
    #expect(image.pixelsWide == 900 && image.pixelsHigh == 1200)

    let text = folder.appending(path: "notes.png")
    try Data("not a picture".utf8).write(to: text)
    #expect(AppCover.png(fromImageAt: text) == nil)
  }

  @Test func bundlePathSkipsWhatIsNotInstalled() {
    #expect(AppCover.bundlePath(in: [#"open -a "/Applications/Not There.app""#, "open -a \"\(finder)\""]) == finder)
    #expect(AppCover.bundlePath(in: ["echo hello"]) == nil)
  }

  // MARK: Saving

  private let endpoint = APIEndpoint.loopback(port: 47990, token: "tok", certSHA256: "00")

  private func model(_ stub: ServiceStub, covers: URL) async -> AppModel {
    let model = AppModel(mode: .attached(endpoint), computerName: "Mac mini", makeClient: { _ in stub.client },
                         readAddresses: { HostAddresses(lanIPv4: "10.0.0.2") }, coversFolder: covers)
    model.activate()
    #expect(await eventually { model.appsLoaded && !model.apps.isEmpty })
    return model
  }

  private func apps(_ entries: String...) -> String {
    #"{"apps":[\#(entries.joined(separator: ","))]}"#
  }

  @Test func savingACoverWritesAFileAndRemovesTheOldOne() async throws {
    let parent = try temporaryFolder()
    defer { try? FileManager.default.removeItem(at: parent) }
    // The folder doesn't exist until the first cover is saved.
    let covers = parent.appending(path: "covers")
    let old = covers.appending(path: "app-old.png")
    let stub = ServiceStub.typical()
    stub.set("/api/apps", apps(#"{"name":"Safari","uuid":"A","image-path":"\#(old.path)"}"#))
    stub.set("POST /api/apps", #"{"status":true}"#)
    let model = await model(stub, covers: covers)

    #expect(await model.saveApp(model.apps[0], index: 0, cover: Data("new".utf8)))
    let request = try #require(stub.requests.last { $0.method == "POST" && $0.path == "/api/apps" })
    let body = try #require(try JSONSerialization.jsonObject(with: request.body) as? [String: Any])
    let path = try #require(body["image-path"] as? String)
    #expect(path.hasPrefix(covers.path + "/app-") && path.hasSuffix(".png"))
    #expect(try Data(contentsOf: URL(fileURLWithPath: path)) == Data("new".utf8))

    // Once the service lists the new cover, replacing it again deletes the file it replaced.
    stub.set("/api/apps", apps(#"{"name":"Safari","uuid":"A","image-path":"\#(path)"}"#))
    await model.refresh(full: true)
    var changed = model.apps[0]
    changed.imagePath = ""
    stub.set("/api/apps", apps(#"{"name":"Safari","uuid":"A"}"#))
    #expect(await model.saveApp(changed, index: 0))
    #expect(!FileManager.default.fileExists(atPath: path))
  }

  @Test func onlyUnusedCoversMadeHereAreDeleted() async throws {
    let covers = try temporaryFolder()
    let elsewhere = try temporaryFolder()
    defer {
      try? FileManager.default.removeItem(at: covers)
      try? FileManager.default.removeItem(at: elsewhere)
    }
    let shared = covers.appending(path: "app-shared.png")
    let downloaded = covers.appending(path: "igdb_1.png")
    let own = elsewhere.appending(path: "app-own.png")
    for file in [shared, downloaded, own] {
      try Data("x".utf8).write(to: file)
    }
    let first = #"{"name":"One","uuid":"A","image-path":"\#(shared.path)"}"#
    let second = #"{"name":"Two","uuid":"B","image-path":"\#(shared.path)"}"#
    let third = #"{"name":"Three","uuid":"C","image-path":"\#(downloaded.path)"}"#
    let fourth = #"{"name":"Four","uuid":"D","image-path":"\#(own.path)"}"#
    let stub = ServiceStub.typical()
    stub.set("/api/apps", apps(first, second, third, fourth))
    stub.set("POST /api/apps/delete", #"{"status":true}"#)
    let model = await model(stub, covers: covers)
    let entries = model.apps

    stub.set("/api/apps", apps(second, third, fourth))
    await model.deleteApp(entries[0], index: 0)
    #expect(FileManager.default.fileExists(atPath: shared.path), "another app still uses it")
    stub.set("/api/apps", apps(third, fourth))
    await model.deleteApp(entries[1], index: 0)
    #expect(!FileManager.default.fileExists(atPath: shared.path))
    stub.set("/api/apps", apps(#"{"name":"Desktop","virtual-display-layout":"automatic"}"#))
    await model.deleteApp(entries[2], index: 0)
    await model.deleteApp(entries[3], index: 0)
    #expect(FileManager.default.fileExists(atPath: downloaded.path))
    #expect(FileManager.default.fileExists(atPath: own.path))
  }

  @Test func aFailedSaveLeavesNoCoverBehind() async throws {
    let covers = try temporaryFolder()
    defer { try? FileManager.default.removeItem(at: covers) }
    let stub = ServiceStub.typical()
    stub.set("POST /api/apps", status: 400, #"{"status":false}"#)
    let model = await model(stub, covers: covers)
    #expect(await model.saveApp(AppEntry(name: "Safari"), index: nil, cover: Data("new".utf8)) == false)
    #expect(model.notice == "Couldn't save the app.")
    #expect(try FileManager.default.contentsOfDirectory(atPath: covers.path).isEmpty)
  }
}
