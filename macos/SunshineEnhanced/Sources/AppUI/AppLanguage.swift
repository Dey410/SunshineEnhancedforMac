import Foundation

/// The app's language. It follows the service's `locale` setting in `sunshine.conf`,
/// and falls back to macOS when unset.
public enum AppLanguage {
  /// The languages to prefer for the service's locale, or nil to follow macOS.
  /// The app has English and Simplified Chinese.
  public static func languages(forServiceLocale locale: String?) -> [String]? {
    guard let locale = locale?.lowercased().replacingOccurrences(of: "-", with: "_") else {
      return nil
    }
    switch locale {
    case "zh", "zh_cn", "zh_hans":
      return ["zh-Hans", "en"]
    case "en", "en_us", "en_gb":
      return ["en"]
    default:
      return nil
    }
  }

  /// A setting from the service's config file, read the way the service reads it: one
  /// `key = value` per line, with `#` starting a comment.
  public static func configValue(_ key: String, in text: String) -> String? {
    var found: String?
    for line in text.split(whereSeparator: \.isNewline) {
      let content = line.split(separator: "#", maxSplits: 1, omittingEmptySubsequences: false).first ?? ""
      guard let equals = content.firstIndex(of: "=") else {
        continue
      }
      let name = content[..<equals].trimmingCharacters(in: .whitespaces)
      let value = content[content.index(after: equals)...].trimmingCharacters(in: .whitespaces)
      if name == key, !value.isEmpty {
        found = value
      }
    }
    return found
  }

  /// The service's config file: ~/.config/sunshine-enhanced/sunshine.conf, under the HOME it runs with.
  public static func serviceConfigFile(environment: [String: String]) -> URL {
    let home = environment["HOME"].map { URL(fileURLWithPath: $0) } ?? FileManager.default.homeDirectoryForCurrentUser
    return home.appending(path: ".config/sunshine-enhanced/sunshine.conf")
  }

  /// Prefer the service's language for this launch. Call before any window or string is made.
  /// It goes into the arguments domain, as `-AppleLanguages` on the command line would, so it
  /// isn't saved and doesn't override a language chosen for the app in System Settings later.
  public static func applyServiceLocale(environment: [String: String] = ProcessInfo.processInfo.environment,
                                        defaults: UserDefaults = .standard) {
    let file = serviceConfigFile(environment: environment)
    guard let text = try? String(contentsOf: file, encoding: .utf8),
          let languages = languages(forServiceLocale: configValue("locale", in: text))
    else {
      return
    }
    var arguments = defaults.volatileDomain(forName: UserDefaults.argumentDomain)
    guard arguments["AppleLanguages"] == nil else {
      return  // the command line chose already
    }
    arguments["AppleLanguages"] = languages
    defaults.setVolatileDomain(arguments, forName: UserDefaults.argumentDomain)
  }

  /// The locale to write dates in: the language the app shows, not the region's language.
  public static var locale: Locale {
    Locale(identifier: Bundle.main.preferredLocalizations.first ?? "en")
  }
}
