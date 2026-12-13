import AppKit
import Foundation
import HostKit
import Testing

@testable import AppUI

/// The Apps page shows what devices show, in the same order.
@MainActor
@Suite struct AppLibraryTests {
  private static let apps = """
    {"apps":[
      {"uuid":"r","name":"桌面 · 替换主屏","virtual-display-layout":"exclusive"},
      {"uuid":"x","name":"xcode","detached":["open -a Xcode"]},
      {"uuid":"d","name":"桌面","virtual-display-layout":"automatic"},
      {"uuid":"s","name":"Safari","detached":["open -a Safari"]}
    ]}
    """

  private func model(_ stub: ServiceStub) async -> AppModel {
    let model = AppModel(mode: .attached(.loopback(port: 47990, token: "tok", certSHA256: "00")), computerName: "Mac mini",
                         makeClient: { _ in stub.client }, readAddresses: { HostAddresses(lanIPv4: "10.0.0.2") })
    model.activate()
    #expect(await eventually { model.appsLoaded && !model.apps.isEmpty && model.config != nil })
    return model
  }

  @Test func withoutAnOrderOfItsOwnTheListIsSortedByNameLikeVoidLink() async {
    let stub = ServiceStub.typical()
    stub.set("/api/apps", Self.apps)
    let model = await model(stub)
    #expect(model.appsAsDevicesShow.map(\.app.uuid) == ["s", "x", "d", "r"])
    // Saving an entry names it by its place in the service's list.
    #expect(model.appsAsDevicesShow.map(\.index) == [3, 1, 2, 0])
  }

  @Test func movingAnAppKeepsTheOrderAndTellsDevicesToShowIt() async throws {
    let stub = ServiceStub.typical()
    stub.set("/api/apps", Self.apps)
    stub.set("POST /api/apps/reorder", #"{"status":true}"#)
    stub.set("PATCH /api/config", #"{"status":true,"appliedNow":true}"#)
    let model = await model(stub)

    #expect(await model.reorderApps(uuids: ["d", "s", "x", "r"]))
    let order = try #require(stub.requests.last { $0.path == "/api/apps/reorder" })
    #expect(try JSONDecoder().decode([String: [String]].self, from: order.body) == ["order": ["d", "s", "x", "r"]])
    let setting = try #require(stub.requests.last { $0.method == "PATCH" && $0.path == "/api/config" })
    #expect(try JSONDecoder().decode([String: String].self, from: setting.body) == ["legacy_ordering": "enabled"])
  }

  @Test func anOrderAlreadyInUseIsShownAsIsAndNotTurnedOnAgain() async {
    let stub = ServiceStub.typical()
    stub.set("/api/apps", Self.apps)
    stub.set("/api/config", #"{"status":true,"legacy_ordering":"enabled"}"#)
    stub.set("POST /api/apps/reorder", #"{"status":true}"#)
    let model = await model(stub)
    #expect(model.appsAsDevicesShow.map(\.app.uuid) == ["r", "x", "d", "s"])

    #expect(await model.reorderApps(uuids: ["r", "x", "s", "d"]))
    #expect(!stub.requests.contains { $0.method == "PATCH" })
  }

  @Test func anOrderThatCannotBeSavedIsReported() async {
    let stub = ServiceStub.typical()
    stub.set("/api/apps", Self.apps)
    stub.set("POST /api/apps/reorder", status: 400, "{}")
    let model = await model(stub)
    #expect(await !model.reorderApps(uuids: ["d", "s", "x", "r"]))
    #expect(model.notice != nil)
    #expect(model.appsAsDevicesShow.map(\.app.uuid) == ["s", "x", "d", "r"])
  }

  @Test func thumbnailsAreSmall() throws {
    let cover = try #require(AppCover.png(forAppAt: "/System/Library/CoreServices/Finder.app"))
    let image = try #require(AppCover.thumbnail(of: cover, maxPixels: 360))
    #expect(image.width == 270 && image.height == 360)
    #expect(AppCover.thumbnail(of: Data("no".utf8), maxPixels: 360) == nil)
  }
}
