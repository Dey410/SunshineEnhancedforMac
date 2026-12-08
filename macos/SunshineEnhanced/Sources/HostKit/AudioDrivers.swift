import Foundation

/// Installation status of Sunshine Enhanced's Core Audio HAL virtual drivers on this Mac.
public struct AudioDriverStatus: Equatable, Sendable {
  /// Whether `SunshineEnhancedSpeaker.driver` is installed in `/Library/Audio/Plug-Ins/HAL`.
  public var virtualSpeakerInstalled: Bool
  /// Whether `SunshineEnhancedMicrophone.driver` is installed in `/Library/Audio/Plug-Ins/HAL`.
  public var virtualMicrophoneInstalled: Bool
  /// Whether the installed HAL drivers predate the bundled dynamic-visibility drivers.
  public var needsUpdate: Bool

  public init(virtualSpeakerInstalled: Bool = false,
              virtualMicrophoneInstalled: Bool = false,
              needsUpdate: Bool = false) {
    self.virtualSpeakerInstalled = virtualSpeakerInstalled
    self.virtualMicrophoneInstalled = virtualMicrophoneInstalled
    self.needsUpdate = needsUpdate
  }

  /// Standard HAL plug-ins folder that Core Audio loads drivers from.
  public static let halDirectory = URL(fileURLWithPath: "/Library/Audio/Plug-Ins/HAL")
  public static let speakerDriverName = "SunshineEnhancedSpeaker.driver"
  public static let microphoneDriverName = "SunshineEnhancedMicrophone.driver"
  /// `Info.plist` flag indicating the HAL driver hides its audio device until acquired during streaming.
  public static let dynamicVisibilityPlistKey = "SunshineDynamicVisibility"

  /// Inspect the HAL plug-ins folder for Sunshine Enhanced's virtual speaker and microphone drivers.
  public static func current(in directory: URL = halDirectory,
                             bundleURL: URL = Bundle.main.bundleURL,
                             fileManager: FileManager = .default) -> AudioDriverStatus {
    let speakerURL = directory.appending(path: speakerDriverName)
    let micURL = directory.appending(path: microphoneDriverName)
    let speakerInstalled = fileManager.fileExists(atPath: speakerURL.path)
    let micInstalled = fileManager.fileExists(atPath: micURL.path)

    let needsUpdate: Bool
    if speakerInstalled && micInstalled && hasBundledDrivers(bundleURL: bundleURL, fileManager: fileManager) {
      let bundledBase = bundleURL.appending(path: "Contents/Library/Audio/Plug-Ins/HAL")
      let speakerNeedsUpdate =
        supportsDynamicVisibility(driverURL: bundledBase.appending(path: speakerDriverName))
        && !supportsDynamicVisibility(driverURL: speakerURL)
      let micNeedsUpdate =
        supportsDynamicVisibility(driverURL: bundledBase.appending(path: microphoneDriverName))
        && !supportsDynamicVisibility(driverURL: micURL)
      needsUpdate = speakerNeedsUpdate || micNeedsUpdate
    } else {
      needsUpdate = false
    }

    return AudioDriverStatus(
      virtualSpeakerInstalled: speakerInstalled,
      virtualMicrophoneInstalled: micInstalled,
      needsUpdate: needsUpdate
    )
  }

  private static func supportsDynamicVisibility(driverURL: URL) -> Bool {
    let plistURL = driverURL.appending(path: "Contents/Info.plist")
    guard let plist = NSDictionary(contentsOf: plistURL) else { return false }
    return (plist[dynamicVisibilityPlistKey] as? Bool) == true
  }

  /// Whether the running app bundle contains both signed virtual audio HAL drivers ready to install.
  public static func hasBundledDrivers(bundleURL: URL = Bundle.main.bundleURL,
                                       fileManager: FileManager = .default) -> Bool {
    let base = bundleURL.appending(path: "Contents/Library/Audio/Plug-Ins/HAL")
    return fileManager.fileExists(atPath: base.appending(path: speakerDriverName).path)
      && fileManager.fileExists(atPath: base.appending(path: microphoneDriverName).path)
  }

  /// Shell command users can run to install the bundled virtual audio drivers with admin approval.
  public static func installCommand(bundleURL: URL = Bundle.main.bundleURL) -> String {
    let bundledScript = bundleURL.appending(path: "Contents/Resources/scripts/macos_install_virtual_speaker.sh").path
    if FileManager.default.fileExists(atPath: bundledScript) {
      return "sudo \"\(bundledScript)\""
    }
    return "sudo \"/Applications/Sunshine Enhanced for Mac.app/Contents/Resources/scripts/macos_install_virtual_speaker.sh\""
  }

  /// Direct shell command that copies the bundled HAL drivers into `/Library/Audio/Plug-Ins/HAL`
  /// and restarts Core Audio (suitable for passing to macOS admin privilege elevation).
  public static func bundledInstallScript(bundleURL: URL = Bundle.main.bundleURL) -> String {
    let escapedApp = bundleURL.path.replacingOccurrences(of: "'", with: "'\\''")
    let halSrc = "\(escapedApp)/Contents/Library/Audio/Plug-Ins/HAL"
    return [
      "mkdir -p '/Library/Audio/Plug-Ins/HAL'",
      "rm -rf '/Library/Audio/Plug-Ins/HAL/\(speakerDriverName)' '/Library/Audio/Plug-Ins/HAL/\(microphoneDriverName)'",
      "ditto '\(halSrc)/\(speakerDriverName)' '/Library/Audio/Plug-Ins/HAL/\(speakerDriverName)'",
      "ditto '\(halSrc)/\(microphoneDriverName)' '/Library/Audio/Plug-Ins/HAL/\(microphoneDriverName)'",
      "chown -R root:wheel '/Library/Audio/Plug-Ins/HAL/\(speakerDriverName)' '/Library/Audio/Plug-Ins/HAL/\(microphoneDriverName)'",
      "killall coreaudiod",
    ].joined(separator: " && ")
  }
}
