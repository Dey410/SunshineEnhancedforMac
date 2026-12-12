import Foundation
import Testing

@testable import HostKit

/// Values the service keeps as text: global commands and a device's display mode.
@Suite struct ServiceValuesTests {
  private func pairs(_ commands: [AppPrepCommand]) -> [[String]] {
    commands.map { [$0.doCmd, $0.undoCmd] }
  }

  @Test func globalCommandsSurviveTheConfigFile() throws {
    let commands = [
      AppPrepCommand(doCmd: ##"sh -c '[ -f /tmp/a ] && echo "#1"'"##, undoCmd: ""),
      AppPrepCommand(doCmd: "", undoCmd: "/usr/bin/open -a 音乐"),
      AppPrepCommand(),
    ]
    let text = AppPrepCommand.encodeList(commands)
    // The service counts brackets to find the end of the list, and takes # for a comment.
    #expect(text.filter { $0 == "[" }.count == 1 && text.filter { $0 == "]" }.count == 1)
    #expect(text.hasPrefix("[") && text.hasSuffix("]"))
    #expect(!text.contains("#") && !text.contains("\n") && !text.contains(#"\/"#))
    #expect(pairs(AppPrepCommand.decodeList(text)) == pairs(Array(commands.prefix(2))))
    #expect(pairs(ServiceConfig(values: ["global_prep_cmd": text]).globalPrepCmds) == pairs(Array(commands.prefix(2))))
  }

  @Test func noGlobalCommandsRemoveTheSetting() {
    #expect(AppPrepCommand.encodeList([]).isEmpty)
    #expect(AppPrepCommand.encodeList([AppPrepCommand()]).isEmpty)
    #expect(AppPrepCommand.decodeList(nil).isEmpty)
    #expect(AppPrepCommand.decodeList("[]").isEmpty)
    #expect(AppPrepCommand.decodeList("broken").isEmpty)
  }

  @Test(arguments: [
    ("2560x1440x60", 2560, 1440, 60.0, "2560x1440x60"),
    ("2752x2064x120000", 2752, 2064, 120.0, "2752x2064x120"),
    ("1920x1080x59.94", 1920, 1080, 59.94, "1920x1080x59.94"),
  ])
  func displayModesReadAsTheServiceReadsThem(text: String, width: Int, height: Int, rate: Double, saved: String) throws {
    let mode = try #require(ClientDisplayMode(text))
    #expect(mode == ClientDisplayMode(width: width, height: height, refreshRate: rate))
    #expect(mode.text == saved)
  }

  @Test func brokenDisplayModesAreIgnored() {
    for text in ["", "2560x1440", "x", "axbxc", "0x1440x60", "2560x1440x0", "2560x1440x60x1"] {
      #expect(ClientDisplayMode(text) == nil, "\(text)")
    }
  }

  @Test func displaySizesAreEvenAndWithinRange() {
    #expect(ClientDisplayMode.isValidSize(width: 640, height: 480))
    #expect(ClientDisplayMode.isValidSize(width: 7680, height: 4320))
    #expect(!ClientDisplayMode.isValidSize(width: 2561, height: 1440))
    #expect(!ClientDisplayMode.isValidSize(width: 638, height: 480))
    #expect(!ClientDisplayMode.isValidSize(width: 7680, height: 4322))
  }
}
