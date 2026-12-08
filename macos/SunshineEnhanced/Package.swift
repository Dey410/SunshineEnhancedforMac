// swift-tools-version: 6.0
// The native macOS app: its main window, Settings window and menu bar. The streaming service is
// Sunshine Enhanced's C++ binary, which this app starts as a child process (see HostKit/ServiceProcess).
// Strings live in Resources/Localizable.xcstrings, which CMake compiles into the app bundle's
// Contents/Resources: a SwiftPM resource bundle can't sit inside the hand-assembled .app.
import PackageDescription

let package = Package(
  name: "SunshineEnhanced",
  defaultLocalization: "en",
  platforms: [.macOS(.v15)],
  products: [
    .executable(name: "SunshineEnhanced", targets: ["SunshineEnhanced"]),
  ],
  targets: [
    // Talks to the service: starts and watches it, and calls its HTTPS API. No UI.
    .target(name: "HostKit"),
    // The SwiftUI views and the model behind them.
    .target(name: "AppUI", dependencies: ["HostKit"]),
    .executableTarget(name: "SunshineEnhanced", dependencies: ["AppUI", "HostKit"]),
    // Answers API requests in place of the service, for both test targets.
    .target(name: "HostKitTestSupport", dependencies: ["HostKit"], path: "Tests/Support"),
    .testTarget(name: "HostKitTests", dependencies: ["HostKit", "HostKitTestSupport"]),
    .testTarget(name: "AppUITests", dependencies: ["AppUI", "HostKit", "HostKitTestSupport"]),
  ]
)
