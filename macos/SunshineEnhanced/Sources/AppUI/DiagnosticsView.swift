import HostKit
import SwiftUI

/// Unified Tools page: compact horizontal sub-bar switching between Diagnostics & Network,
/// Test Toolbox, and Live Logs so every tool (especially Logs) gets the full window width.
public struct DiagnosticsView: View {
  let model: AppModel
  @Environment(\.openSettings) private var openSettings

  public init(model: AppModel) {
    self.model = model
  }

  private var issueCount: Int {
    DoctorSummary.totalProblems(for: model)
  }

  public var body: some View {
    let tabBinding = Binding<DiagnosticsTab>(
      get: { model.selectedDiagnosticsTab },
      set: { model.selectedDiagnosticsTab = $0 }
    )

    VStack(spacing: 0) {
      HStack(spacing: 12) {
        Picker("Tools", selection: tabBinding) {
          Text("Diagnostics & Network").tag(DiagnosticsTab.doctor)
          Text("Test Toolbox").tag(DiagnosticsTab.toolbox)
          Text("History").tag(DiagnosticsTab.history)
          Text("Logs").tag(DiagnosticsTab.logs)
        }
        .pickerStyle(.segmented)
        .labelsHidden()
        .fixedSize()

        Spacer(minLength: 8)

        if model.selectedDiagnosticsTab != .doctor && issueCount > 0 {
          Button {
            model.selectedDiagnosticsTab = .doctor
          } label: {
            Label("\(issueCount) items need attention", systemImage: "exclamationmark.triangle.fill")
              .font(.caption.weight(.medium))
              .foregroundStyle(.orange)
              .padding(.horizontal, 9)
              .padding(.vertical, 4)
              .background(Color.orange.opacity(0.13), in: .capsule)
          }
          .buttonStyle(.plain)
        }
      }
      .padding(.horizontal, 20)
      .padding(.vertical, 9)
      .background(Color(nsColor: .underPageBackgroundColor).opacity(0.45))

      Divider()

      Group {
        switch model.selectedDiagnosticsTab {
        case .doctor:
          DoctorView(model: model) { tab in
            model.selectedSettingsTab = tab
            openSettings()
          }
        case .toolbox:
          ToolboxView(model: model)
        case .history:
          SessionHistoryView(model: model)
        case .logs:
          LogsView(model: model)
        }
      }
      .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
  }
}

/// Shared diagnostics issue calculation so the Tools sidebar count always matches `DoctorView`.
enum DoctorSummary {
  @MainActor
  static func desktopAppPresent(in model: AppModel) -> Bool {
    model.appsLoaded && model.hasSystemDesktop
  }

  @MainActor
  static func complete(_ model: AppModel) -> Bool {
    model.phase == .running && model.hostLoaded && !model.hostRefreshFailed && model.appsLoaded && model.logsLoaded &&
      model.permissions.checksComplete
  }

  @MainActor
  static func audioReady(in model: AppModel) -> Bool {
    model.audioDrivers.virtualSpeakerInstalled && model.audioDrivers.virtualMicrophoneInstalled
  }

  @MainActor
  static func deniedPermissionsCount(in model: AppModel) -> Int {
    [
      model.permissions.screenRecording,
      model.permissions.systemAudio,
      model.permissions.accessibility,
      model.permissions.localNetwork,
    ].filter { $0 == .denied }.count
  }

  @MainActor
  static func totalProblems(for model: AppModel, findings: [LogFinding]? = nil) -> Int {
    let activeFindings = findings ?? LogDiagnostics.analyze(model.logEntries)
    var n = 0
    if model.phase != .running { n += 1 }
    if model.hostLoaded {
      n += deniedPermissionsCount(in: model)
      if !audioReady(in: model) { n += 1 }
    }
    if model.appsLoaded && !desktopAppPresent(in: model) { n += 1 }
    if model.logsLoaded { n += activeFindings.count }
    if unstableStream(in: model) != nil { n += 1 }
    return n
  }

  /// The first stream whose device keeps losing the picture.
  @MainActor
  static func unstableStream(in model: AppModel) -> ActiveSession? {
    model.streams.first { model.health(of: $0).isUnstable }
  }
}
