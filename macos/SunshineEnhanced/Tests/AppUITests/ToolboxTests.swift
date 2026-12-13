import AVFoundation
import AppKit
import HostKit
import SwiftUI
import Testing

@testable import AppUI

@MainActor
@Suite struct ToolboxTests {
  private let mac = TestScreen(id: 1, name: "Studio Display", visibleFrame: CGRect(x: 0, y: 0, width: 2560, height: 1400))
  private let second = TestScreen(id: 2, name: "Side", visibleFrame: CGRect(x: 2560, y: 0, width: 1920, height: 1080))
  private let device = TestScreen(id: 9, name: "SunshineEnhanced", isDevice: true,
                                  visibleFrame: CGRect(x: -1210, y: -393, width: 1210, height: 834))

  @Test func testsOpenWhereTheyAreOfUse() {
    func ids(_ tool: TestTool, _ screens: [TestScreen]) -> [CGDirectDisplayID] {
      TestWindows.places(for: tool, among: screens).map(\.id)
    }
    // The clock has to be on both to compare them.
    #expect(ids(.latencyClock, [mac, second, device]) == [1, 9])
    #expect(ids(.touchPad, [mac, second, device]) == [9])
    #expect(ids(.framePacing, [mac, device]) == [9])
    // The device's screen alone, as in the exclusive layout, and no device at all.
    #expect(ids(.latencyClock, [device]) == [9])
    #expect(ids(.touchPad, [mac, second]) == [1])
    #expect(ids(.framePacing, []) == [])
  }

  @Test func testWindowsFitTheirScreen() {
    for tool in TestTool.allCases {
      for screen in [mac, device] {
        let frame = TestWindows.frame(for: tool, in: screen.visibleFrame)
        #expect(screen.visibleFrame.contains(frame))
        #expect(frame.width == tool.idealSize.width && frame.height == tool.idealSize.height)
      }
    }
    // An iPad at a large scale has few points.
    let small = CGRect(x: 100, y: 50, width: 590, height: 400)
    let frame = TestWindows.frame(for: .touchPad, in: small)
    #expect(small.contains(frame) && frame.width == 531 && frame.height == 360)
  }

  @Test func windowsOpenOncePerScreenAndCloseWithIt() throws {
    var screens = [mac, device]
    var shown = 0
    var count = 0
    let windows = TestWindows(screens: { screens }, show: { _ in shown += 1 })
    windows.onOpen = { count += 1 }
    windows.onClose = { count -= 1 }

    windows.open(.latencyClock, deviceName: "iPad Pro")
    #expect(windows.isOpen(.latencyClock) && !windows.isOpen(.touchPad))
    #expect(count == 2 && shown == 2)
    let onDevice = try #require(windows.window(.latencyClock, on: 9))
    #expect(device.visibleFrame.contains(onDevice.frame))
    #expect(onDevice.subtitle == "iPad Pro")
    #expect(windows.window(.latencyClock, on: 1)?.subtitle == "Studio Display")

    // Opening it again brings the same windows forward.
    windows.open(.latencyClock)
    #expect(count == 2 && shown == 4)
    #expect(windows.window(.latencyClock, on: 9) === onDevice)

    // The stream ended and its screen went.
    windows.open(.touchPad)
    screens = [mac]
    windows.refreshScreens()
    #expect(windows.openScreens[.latencyClock] == [1])
    #expect(!windows.isOpen(.touchPad) && count == 1)

    // Closed by its button, then by the page.
    windows.window(.latencyClock, on: 1)?.performClose(nil)
    windows.window(.latencyClock, on: 1)?.close()
    #expect(!windows.isOpen(.latencyClock) && count == 0)
    windows.close(.latencyClock)
    #expect(count == 0)
  }

  @Test func microphoneCheckNamesTheNextStep() {
    func check(enabled: Bool? = true, driver: Bool = true, device: String? = nil, present: Bool = false,
               phase: MicrophoneMonitor.Phase = .idle, heard: Bool = false) -> MicrophoneCheck {
      MicrophoneCheck(enabled: enabled, driverInstalled: driver, device: device, inputPresent: present,
                      phase: phase, heard: heard)
    }
    #expect(check(enabled: false) == .off(streaming: false))
    #expect(check(enabled: false, driver: false, device: "iPad") == .off(streaming: true))
    #expect(check(driver: false) == .driverMissing)
    #expect(check() == .noStream)
    // With the service off the settings aren't known, and neither is a missing driver the problem.
    #expect(check(enabled: nil, driver: false) == .noStream)
    #expect(check(device: "iPad") == .silent(device: "iPad"))
    #expect(check(device: "iPad", present: true) == .ready(device: "iPad"))
    #expect(check(device: "iPad", present: true, phase: .listening, heard: true) == .listening(device: "iPad", heard: true))
    #expect(check(device: "iPad", present: true, phase: .denied) == .denied)
    #expect(check(device: "iPad", present: true, phase: .denied).isProblem)
    #expect(!check(device: "iPad").isProblem)
  }

  @Test func levelsFollowLoudnessOnAnyThread() async throws {
    nonisolated func buffer(_ amplitude: Float) throws -> AVAudioPCMBuffer {
      let format = try #require(AVAudioFormat(standardFormatWithSampleRate: 48_000, channels: 1))
      let buffer = try #require(AVAudioPCMBuffer(pcmFormat: format, frameCapacity: 1024))
      buffer.frameLength = 1024
      for index in 0..<1024 {
        buffer.floatChannelData![0][index] = index.isMultiple(of: 2) ? amplitude : -amplitude
      }
      return buffer
    }
    #expect(MicrophoneMonitor.level(of: try buffer(0)) == 0)
    #expect(MicrophoneMonitor.level(of: try buffer(1)) == 1)
    #expect(abs(MicrophoneMonitor.level(of: try buffer(0.1)) - 35.0 / 55) < 0.001)

    // Core Audio calls the tap off the main thread, where a block bound to the main actor traps.
    let level = await withCheckedContinuation { continuation in
      DispatchQueue.global().async {
        let tap = MicrophoneMonitor.tap { continuation.resume(returning: $0) }
        tap(try! buffer(1), AVAudioTime(hostTime: 0))
      }
    }
    #expect(level == 1)
  }
}
