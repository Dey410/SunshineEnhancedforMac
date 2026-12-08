import Foundation
import HostKit
import IOKit
import SystemConfiguration

/// What kind of Mac this is, for the picture beside its name on Home.
public enum MacModel {
  /// The SF Symbol for a product name such as "Mac mini (2024)".
  public static func symbol(forProductName name: String?) -> String {
    guard let name else {
      return "desktopcomputer"
    }
    if name.contains("MacBook") {
      return "laptopcomputer"
    }
    if name.contains("mini") {
      return "macmini"
    }
    if name.contains("Studio") {
      return "macstudio"
    }
    if name.contains("Mac Pro") {
      return "macpro.gen3"
    }
    return "desktopcomputer"
  }

  /// This Mac's product name, such as "Mac mini (2024)", from the device tree.
  public static func productName() -> String? {
    let entry = IORegistryEntryFromPath(kIOMainPortDefault, "IODeviceTree:/product")
    guard entry != IO_OBJECT_NULL else {
      return nil
    }
    defer { IOObjectRelease(entry) }
    guard let value = IORegistryEntryCreateCFProperty(entry, "product-name" as CFString, kCFAllocatorDefault, 0)?
      .takeRetainedValue() as? Data
    else {
      return nil
    }
    let name = String(decoding: value.prefix { $0 != 0 }, as: UTF8.self)
    return name.isEmpty ? nil : name
  }

  /// The Mac's name from Sharing settings, such as "Mac mini".
  public static func computerName() -> String {
    SCDynamicStoreCopyComputerName(nil, nil) as String? ?? "Mac"
  }

  /// Whether this Mac is a MacBook (with a physical lid).
  public static func isLaptop(productName: String? = productName()) -> Bool {
    symbol(forProductName: productName) == "laptopcomputer"
  }

  /// Whether macOS 27+ virtual HID touchscreen helper (`SunshineEnhancedTouch.app`) is available
  /// and signed with the virtual HID device entitlement.
  public static func usesVirtualTouchscreen(
    osMajor: Int = ProcessInfo.processInfo.operatingSystemVersion.majorVersion,
    bundleURL: URL = Bundle.main.bundleURL,
    fileManager: FileManager = .default
  ) -> Bool {
    guard osMajor >= 27 else { return false }
    let url = bundleURL.appending(path: "Contents/Helpers/SunshineEnhancedTouch.app")
    guard fileManager.fileExists(atPath: url.path) else { return false }
    return TouchHelperStatus.hasVirtualHIDEntitlement(at: url)
  }
}
