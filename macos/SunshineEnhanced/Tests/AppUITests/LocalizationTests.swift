import Foundation
import Testing

@testable import AppUI

/// Checks the string catalog against the code: every string the app shows has a Simplified
/// Chinese translation, and the catalog holds nothing the app no longer uses. The command line
/// build doesn't extract strings the way Xcode does, so this stands in for it.
@Suite struct LocalizationTests {
  private static let packageRoot = URL(fileURLWithPath: #filePath)
    .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()

  /// The catalog's keys and their Simplified Chinese values.
  private static func catalog() throws -> [String: String] {
    let data = try Data(contentsOf: packageRoot.appending(path: "Resources/Localizable.xcstrings"))
    let json = try #require(try JSONSerialization.jsonObject(with: data) as? [String: Any])
    #expect(json["sourceLanguage"] as? String == "en")
    let strings = try #require(json["strings"] as? [String: [String: Any]])
    var values: [String: String] = [:]
    for (key, entry) in strings {
      let localizations = entry["localizations"] as? [String: Any]
      let unit = (localizations?["zh-Hans"] as? [String: Any])?["stringUnit"] as? [String: Any]
      values[key] = unit?["state"] as? String == "translated" ? unit?["value"] as? String : nil
      if values[key] == nil {
        Issue.record("\(key) has no Simplified Chinese translation")
      }
    }
    return values
  }

  /// The localized string literals in the app's sources, with interpolations as `%`.
  private static func literals() throws -> Set<String> {
    let sources = packageRoot.appending(path: "Sources")
    let files = try #require(FileManager.default.enumerator(at: sources, includingPropertiesForKeys: nil))
      .compactMap { $0 as? URL }.filter { $0.pathExtension == "swift" }
    let calls = #"(?:\b(?:Text|Button|Label|Section|Toggle|LabeledContent|Tab|MenuRow|Picker|confirmationDialog|alert|help)\(|String\(localized:|title:)\s*"((?:[^"\\]|\\.)*)""#
    let pattern = try NSRegularExpression(pattern: calls)
    var found = Set<String>()
    for file in files {
      let text = try String(contentsOf: file, encoding: .utf8)
      for match in pattern.matches(in: text, range: NSRange(text.startIndex..., in: text)) {
        let literal = String(text[Range(match.range(at: 1), in: text)!])
        if !literal.isEmpty {
          found.insert(normalizeSource(literal))
        }
      }
    }
    // Keys the code builds rather than writes as a literal.
    Page.allCases.forEach { found.insert($0.titleKey) }
    return found
  }

  private static func normalizeSource(_ literal: String) -> String {
    literal.replacingOccurrences(of: #"\\\((?:[^()]|\([^()]*\))*\)"#, with: "%", options: .regularExpression)
  }

  private static func normalizeKey(_ key: String) -> String {
    key.replacingOccurrences(of: #"%(?:\d+\$)?(?:lld|ld|d|@|lf|f)"#, with: "%", options: .regularExpression)
  }

  private static func placeholders(_ text: String) -> Int {
    text.matches(of: /%(?:\d+\$)?(?:lld|ld|d|@|lf|f)/).count
  }

  @Test func everyStringTheAppShowsIsTranslated() throws {
    let keys = Set(try Self.catalog().keys.map(Self.normalizeKey))
    let missing = try Self.literals().subtracting(keys)
    #expect(missing.isEmpty, "Missing from Localizable.xcstrings: \(missing.sorted())")
  }

  @Test func catalogHoldsOnlyStringsInUse() throws {
    let used = try Self.literals()
    let unused = try Self.catalog().keys.filter { !used.contains(Self.normalizeKey($0)) }
    #expect(unused.isEmpty, "Unused in Localizable.xcstrings: \(unused.sorted())")
  }

  @Test func translationsKeepTheirPlaceholders() throws {
    for (key, value) in try Self.catalog() {
      #expect(Self.placeholders(key) == Self.placeholders(value), "\(key) → \(value)")
    }
  }
}
