import Foundation
import HostKit
import Testing

@testable import AppUI

@MainActor
@Suite struct DeviceOptionsTests {
  private static let all = ClientPermissions.all.rawValue
  private static let viewOnly = ClientPermissions.defaultNewClient.rawValue

  private func attachedModel(_ stub: ServiceStub) -> AppModel {
    AppModel(mode: .attached(.loopback(port: 47990, token: "", certSHA256: "")), computerName: "Mac mini",
             makeClient: { _ in stub.client }, readAddresses: { HostAddresses() })
  }

  @Test func sharingNamesWhatItChanges() throws {
    var desk = PairedClient(uuid: "a", name: "Desk")
    desk.virtualDisplayScaleOverride = 150
    let same = PairedClient(uuid: "b", name: "Same", configOverrides: desk.configOverrides)
    #expect(DeviceOption.changes(to: same, from: desk).isEmpty)
    #expect(DeviceOption.sharingWarning(from: desk, among: [desk, same]) == nil)
    #expect(DeviceOption.sharingWarning(from: desk, among: [desk]) == nil)

    let guest = PairedClient(uuid: "c", name: "Guest", perm: Self.viewOnly, virtualDisplayLayout: "extended", allowSleep: false)
    #expect(DeviceOption.changes(to: guest, from: desk) == [.scale, .layout, .touch, .keyboard, .clipboard, .launch, .sleep])
    let warning = try #require(DeviceOption.sharingWarning(from: desk, among: [desk, same, guest]))
    #expect(warning.contains("Guest") && !warning.contains("Same changes") && !warning.contains("\n"))

    // What a device keeps to itself isn't part of it.
    let paused = PairedClient(uuid: "d", name: "Paused", configOverrides: desk.configOverrides, enabled: false,
                              doCmds: [ClientCommandEntry(cmd: "/bin/a")])
    #expect(DeviceOption.changes(to: paused, from: desk).isEmpty)
    // A revoked device gets no permissions, so there are none to announce.
    let revoked = PairedClient(uuid: "e", name: "Revoked", perm: 0, configOverrides: desk.configOverrides)
    #expect(DeviceOption.changes(to: revoked, from: desk).isEmpty)
  }

  @Test func sharingWarnsOfStreamsItEnds() throws {
    let guest = PairedClient(uuid: "a", name: "Guest", perm: Self.viewOnly)
    let streaming = PairedClient(uuid: "b", name: "Streaming", connected: true, perm: Self.all)
    #expect(DeviceOption.endsStream(of: streaming, from: guest))
    #expect(try #require(DeviceOption.sharingWarning(from: guest, among: [guest, streaming])).split(separator: "\n").count == 2)
    // Gaining permissions, or losing them while not streaming, ends nothing.
    #expect(!DeviceOption.endsStream(of: PairedClient(uuid: "a", name: "", connected: true, perm: Self.viewOnly), from: streaming))
    #expect(!DeviceOption.endsStream(of: PairedClient(uuid: "c", name: "", perm: Self.all), from: guest))
  }

  @Test func theSwitchIsTheServices() async throws {
    let stub = ServiceStub.typical()
    let model = attachedModel(stub)
    model.activate()
    #expect(await eventually { !model.clients.isEmpty })
    #expect(model.sharesClientOptions == nil, "an older service can't share them")

    let list = #"{"name":"iPad","uuid":"u1","perm":119480064}"#
    stub.set("/api/clients/list", #"{"named_certs":[\#(list)],"shared_options":false}"#)
    await model.refresh(full: true)
    #expect(await eventually { model.sharesClientOptions == false })

    stub.set("POST /api/clients/shared-options", #"{"status":true}"#)
    stub.set("/api/clients/list", #"{"named_certs":[\#(list)],"shared_options":true}"#)
    await model.setSharesClientOptions(true, from: model.clients[0])
    #expect(model.sharesClientOptions == true && model.notice == nil)
    let request = try #require(stub.requests.last { $0.path == "/api/clients/shared-options" })
    let body = try #require(try JSONSerialization.jsonObject(with: request.body) as? [String: Any])
    #expect(body["shared"] as? Bool == true && body["uuid"] as? String == "u1")

    stub.set("POST /api/clients/shared-options", #"{"status":false}"#)
    await model.setSharesClientOptions(false, from: model.clients[0])
    #expect(model.notice == "Couldn't change whether devices share their options.")
    #expect(await eventually { model.sharesClientOptions == true })
  }
}
