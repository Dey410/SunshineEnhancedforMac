# Sunshine Enhanced for Mac

The native macOS app: a main window, a Settings window and a menu bar panel over Sunshine Enhanced's
streaming service. It is the main executable of `Sunshine Enhanced for Mac.app` (`Contents/MacOS/SunshineEnhanced`)
and runs the service, `Contents/MacOS/SunshineEnhanced`, as its child process.

## How the two talk

The app starts the service with one end of a socket pair as fd 3 and `--native-host-fd=3`
(`src/platform/macos/native_host.h`). Over it, the app sends an access token, and the service answers
with the HTTPS port and the SHA-256 of its certificate, then one line per event (stream started,
pairing PIN needed, …). The app calls the service's HTTPS API on 127.0.0.1 with that token, and
trusts only that certificate. When the app goes away, the socket closes and the service shuts down.
If the service exits with code 75 it asked to be restarted.

The service also asks the app for this Mac's routing table over the socket, to tell a client at home
from one away. macOS shows other devices' hardware addresses only to code with Local Network access,
and it records that access for the bundle's main executable alone, which is this app. So the app
reads the table (`Sources/HostKit/RoutingTable.swift`) and sends it back; the service reads its own
only when the app doesn't answer.

## Layout

- `Sources/HostKit`: starts and supervises the service, reads its messages, calls its API. No UI.
- `Sources/AppUI`: the SwiftUI views and the model behind them.
- `Sources/SunshineEnhanced`: the app itself: scenes, app delegate, one copy at a time.
- `Resources/Localizable.xcstrings`: English and Simplified Chinese strings. CMake compiles them into
  `Contents/Resources/*.lproj`. The app uses the service's `locale` setting, if it is `zh` or `en`.
- `Tests`: Swift Testing suites; `Tests/Fixtures/fake_service.py` stands in for the service.

## Build and test

CMake builds the app with SwiftPM when it builds the `sunshine` target, and signs it into the bundle
(`cmake/targets/macos.cmake`). On their own:

```bash
swift build
swift test
```

`ctest -R test_component_macos_native_app` runs the same tests from a CMake build tree.
`SUNSHINE_ENHANCED_SNAPSHOTS=<folder> swift test --filter ViewRenderingTests` also saves pictures of
the views in each state.

Open at Login is a launchd agent. For a build without a developer team's signature, such as one
signed with a self-signed certificate, launchd runs the agent only as the build that registered it,
and refuses a reinstalled one ("Launch Constraint Violation"). Registering the agent again fixes
that, but only once Background Task Management has replaced its record of the old build, which it
does within seconds. So when the app is opened and launchd doesn't start its copy, the app registers
the agent again, up to three times twelve seconds apart, and shows a notice with a Turn On Again
button if launchd still refuses. Until the reinstalled app has been opened once, it doesn't open at
login.

## Trying it without streaming

These environment variables change how the app reaches the service:

- `SUNSHINE_ENHANCED_SERVICE`: run another executable as the service, such as
  `Tests/Fixtures/fake_service.py`, which serves sample streams, devices and settings.
- `SUNSHINE_ENHANCED_ATTACH`, `SUNSHINE_ENHANCED_TOKEN`, `SUNSHINE_ENHANCED_CERT_SHA256`: use a service
  that is already running instead of starting one.

The app shares its bundle identifier with the installed Sunshine Enhanced, so to try a build next to it, copy
the bundle and give the copy its own `CFBundleIdentifier` first.
