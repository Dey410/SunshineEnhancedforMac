import AppKit
import HostKit
import SwiftUI
import UniformTypeIdentifiers

/// Unified native macOS Apps & Desktop page: interactive virtual display arrangement & mode
/// preview on top, followed by the full apps.json library (filter, scan `/Applications`, add/edit,
/// reorder, and remove).
public struct AppsView: View {
  let model: AppModel
  @Environment(\.openSettings) private var openSettings
  @State private var searchQuery = ""
  @State private var editingTarget: AppEditTarget?
  @State private var showingScanner = false
  @State private var pendingDelete: (index: Int, app: AppEntry)?
  @State private var restoring = false

  public init(model: AppModel) {
    self.model = model
  }

  private var indexedApps: [(index: Int, app: AppEntry)] {
    let query = searchQuery.trimmingCharacters(in: .whitespacesAndNewlines)
    let all = Array(model.apps.enumerated()).map { (index: $0.offset, app: $0.element) }
    guard !query.isEmpty else { return all }
    return all.filter { item in
      item.app.name.localizedCaseInsensitiveContains(query) ||
        item.app.cmd.localizedCaseInsensitiveContains(query) ||
        item.app.detached.contains { $0.localizedCaseInsensitiveContains(query) }
    }
  }

  private var hasAutoDesktop: Bool {
    model.apps.contains { app in
      app.cmd.isEmpty && app.detached.isEmpty && (
        app.name == "Desktop" || app.name == "桌面" || app.virtualDisplayLayout == "automatic"
      )
    }
  }

  private var hasExtendDesktop: Bool {
    model.apps.contains { app in
      app.cmd.isEmpty && app.detached.isEmpty && (
        app.virtualDisplayLayout == "extended" || app.name.contains("Extend") || app.name.contains("扩展")
      )
    }
  }

  private var hasReplaceDesktop: Bool {
    model.apps.contains { app in
      app.cmd.isEmpty && app.detached.isEmpty && (
        app.virtualDisplayLayout == "exclusive" || app.name.contains("Replace") || app.name.contains("替换")
      )
    }
  }

  private var hasAllBuiltInDesktops: Bool {
    hasAutoDesktop && hasExtendDesktop && hasReplaceDesktop
  }

  private var canReorder: Bool {
    searchQuery.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty &&
      model.apps.count > 1 &&
      model.apps.allSatisfy { !$0.uuid.isEmpty } &&
      model.phase == .running
  }

  public var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 18) {
        DesktopArrangementSection(model: model) {
          model.selectedSettingsTab = .display
          openSettings()
        }

        VStack(alignment: .leading, spacing: 8) {
          HStack {
            Text("Configured Apps")
              .font(.subheadline.weight(.semibold))
              .foregroundStyle(.secondary)
            Spacer()
          }
          .padding(.horizontal, 2)

          headerBar

          if model.apps.isEmpty {
            SurfaceCard(padding: 20) {
              VStack(spacing: 8) {
                Image(systemName: "square.grid.2x2")
                  .font(.system(size: 28, weight: .light))
                  .foregroundStyle(.secondary)
                Text("No apps configured")
                  .font(.headline)
                Text("Scan Applications on this Mac or add a custom launch entry for VoidLink.")
                  .font(.callout)
                  .foregroundStyle(.secondary)
                  .multilineTextAlignment(.center)
                  .frame(maxWidth: 420)
                HStack(spacing: 10) {
                  Button("Scan Mac Apps…") {
                    showingScanner = true
                  }
                  .buttonStyle(.borderedProminent)
                  .disabled(model.phase != .running)
                  Button("Restore Desktop") {
                    restoreDesktop()
                  }
                  .disabled(model.phase != .running || restoring)
                }
                .padding(.top, 4)
              }
              .frame(maxWidth: .infinity)
            }
          } else if indexedApps.isEmpty {
            SurfaceCard(padding: 16) {
              Text("No matching apps")
                .font(.callout)
                .foregroundStyle(.secondary)
            }
          } else {
            SurfaceCard(padding: 0) {
              ForEach(Array(indexedApps.enumerated()), id: \.element.app.id) { displayIdx, item in
                if displayIdx > 0 {
                  Divider().padding(.leading, 14)
                }
                AppLibraryRow(
                  app: item.app,
                  canMoveUp: canReorder && item.index > 0,
                  canMoveDown: canReorder && item.index < model.apps.count - 1,
                  canDelete: model.apps.count > 1,
                  disabled: model.phase != .running,
                  onMoveUp: { moveApp(from: item.index, to: item.index - 1) },
                  onMoveDown: { moveApp(from: item.index, to: item.index + 1) },
                  onEdit: { editingTarget = AppEditTarget(index: item.index, app: item.app) },
                  onDelete: { pendingDelete = item }
                )
              }
            }
          }
        }
      }
      .padding(.horizontal, 24)
      .padding(.vertical, 18)
    }
    .sheet(item: $editingTarget) { target in
      AppEditorSheet(model: model, target: target)
    }
    .sheet(isPresented: $showingScanner) {
      MacAppScannerSheet(model: model)
    }
    .alert(
      pendingDelete.map { String(localized: "Remove \($0.app.name)?") } ?? "",
      isPresented: Binding(
        get: { pendingDelete != nil },
        set: { if !$0 { pendingDelete = nil } }
      )
    ) {
      Button("Cancel", role: .cancel) { pendingDelete = nil }
      Button("Remove", role: .destructive) {
        if let target = pendingDelete {
          pendingDelete = nil
          Task { await model.deleteApp(target.app, index: target.index) }
        }
      }
    } message: {
      Text("This removes the entry from VoidLink's app list without deleting the app from your Mac.")
    }
  }

  private var headerBar: some View {
    HStack(spacing: 10) {
      HStack(spacing: 6) {
        Image(systemName: "magnifyingglass")
          .foregroundStyle(.secondary)
          .font(.caption)
        TextField(String(localized: "Filter apps"), text: $searchQuery)
          .textFieldStyle(.plain)
          .font(.callout)
        if !searchQuery.isEmpty {
          Button {
            searchQuery = ""
          } label: {
            Image(systemName: "xmark.circle.fill")
              .foregroundStyle(.tertiary)
          }
          .buttonStyle(.plain)
        }
      }
      .padding(.horizontal, 9)
      .padding(.vertical, 6)
      .background(.quaternary.opacity(0.6), in: .rect(cornerRadius: 8))
      .frame(maxWidth: 260)

      Spacer(minLength: 8)

      if !hasAllBuiltInDesktops {
        Button {
          restoreDesktop()
        } label: {
          Text("Restore Desktop")
        }
        .disabled(model.phase != .running || restoring)
      }

      Button {
        showingScanner = true
      } label: {
        Label("Scan Mac Apps…", systemImage: "app.badge.checkmark")
      }
      .disabled(model.phase != .running)

      Button {
        editingTarget = AppEditTarget(index: nil, app: AppEntry(name: ""))
      } label: {
        Label("Add App…", systemImage: "plus")
      }
      .buttonStyle(.borderedProminent)
      .disabled(model.phase != .running)
    }
  }

  private func restoreDesktop() {
    restoring = true
    let needAuto = !hasAutoDesktop
    let needExtend = !hasExtendDesktop
    let needReplace = !hasReplaceDesktop
    Task {
      await model.restoreMissingBuiltInDesktops(auto: needAuto, extend: needExtend, replace: needReplace)
      restoring = false
    }
  }

  private func moveApp(from source: Int, to destination: Int) {
    guard source >= 0, destination >= 0, source < model.apps.count, destination < model.apps.count else { return }
    var order = model.apps.map(\.uuid)
    let moved = order.remove(at: source)
    order.insert(moved, at: destination)
    Task { await model.reorderApps(uuids: order) }
  }
}

private struct DesktopArrangementSection: View {
  enum ModeKind: String, CaseIterable, Identifiable {
    case auto, extend, replace
    var id: String { rawValue }
  }

  enum PreviewPath: String, CaseIterable, Identifiable {
    case usb, wifi, away
    var id: String { rawValue }
  }

  let model: AppModel
  let openDisplaySettings: () -> Void

  @State private var selectedMode: ModeKind = .auto
  @State private var previewPath: PreviewPath = .usb
  @State private var arrangementClientID: String?

  private var arrangementClient: PairedClient? {
    if let id = arrangementClientID, let match = model.clients.first(where: { $0.uuid == id }) {
      return match
    }
    return model.clients.first
  }

  private var activeEdge: DisplayEdge {
    guard let client = arrangementClient else { return .right }
    return model.displayEdge(for: client.uuid)
  }

  private var localNetworkDeniedInAuto: Bool {
    selectedMode == .auto && model.permissions.localNetwork == .denied
  }

  private var diagramMode: ArrangementDiagram.Mode {
    switch selectedMode {
    case .extend: .extend
    case .replace: .replace
    case .auto: (previewPath == .away || (previewPath == .wifi && localNetworkDeniedInAuto)) ? .replace : .extend
    }
  }

  private func appPresent(for kind: ModeKind) -> Bool {
    guard !model.apps.isEmpty else { return true }
    switch kind {
    case .auto:
      return model.apps.contains { $0.name == "Desktop" || $0.name == "桌面" || $0.virtualDisplayLayout == "automatic" }
    case .extend:
      return model.apps.contains { $0.name.contains("Extend") || $0.name.contains("扩展") || $0.virtualDisplayLayout == "extended" }
    case .replace:
      return model.apps.contains { $0.name.contains("Replace") || $0.name.contains("替换") || $0.virtualDisplayLayout == "exclusive" }
    }
  }

  private var lockedClientsSummary: String? {
    let locked = model.clients.filter { !$0.virtualDisplayLayout.isEmpty && $0.virtualDisplayLayout != "automatic" }
    guard !locked.isEmpty else { return nil }
    let names = locked.map { client in
      let label = client.virtualDisplayLayout == "exclusive"
        ? String(localized: "Replace Main")
        : String(localized: "Extend")
      return "\(client.name) (\(label))"
    }.joined(separator: String(localized: ", "))
    return String(localized: "Locked: \(names). Overrides VoidLink's choice.")
  }

  private var modeDescription: String {
    switch selectedMode {
    case .auto:
      String(localized: "Uses Extend over USB or Home Wi-Fi, and Replace Main when connecting remotely.")
    case .extend:
      String(localized: "Adds the iPad beside your Mac display so you can drag windows across.")
    case .replace:
      String(localized: "Turns off physical displays and moves the menu bar and Dock onto the iPad.")
    }
  }

  var body: some View {
    let hasEdgeSetting = arrangementClient != nil && model.displayLayout.primaryPhysicalNode != nil

    VStack(alignment: .leading, spacing: 8) {
      HStack {
        Text("Desktop Arrangement")
          .font(.subheadline.weight(.semibold))
          .foregroundStyle(.secondary)
        Spacer()
        Button("Display Settings…", action: openDisplaySettings)
          .buttonStyle(.link)
          .font(.callout)
      }
      .padding(.horizontal, 2)

      SurfaceCard(padding: 16) {
        VStack(alignment: .leading, spacing: 12) {
          HStack(alignment: .top, spacing: 16) {
            ArrangementDiagram(
              mode: diagramMode,
              compact: true,
              edge: activeEdge,
              physicalLabel: model.displayLayout.primaryPhysicalNode?.label,
              clientLabel: arrangementClient?.name ?? "iPad"
            )
            .frame(width: 236)

            VStack(alignment: .leading, spacing: 10) {
              HStack(spacing: 8) {
                Label("Mode Preview", systemImage: "eye")
                  .font(.caption.weight(.medium))
                  .foregroundStyle(.secondary)
                Spacer(minLength: 6)
                if !appPresent(for: selectedMode) {
                  Label("Not in apps.json", systemImage: "exclamationmark.triangle.fill")
                    .font(.caption.weight(.medium))
                    .foregroundStyle(.orange)
                }
              }

              Picker("Display Layout", selection: $selectedMode) {
                Text("Desktop (Auto)").tag(ModeKind.auto)
                Text("Extend").tag(ModeKind.extend)
                Text("Replace Main").tag(ModeKind.replace)
              }
              .pickerStyle(.segmented)
              .labelsHidden()
              .frame(maxWidth: 320)

              Text(verbatim: modeDescription)
                .font(.callout)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)

              if selectedMode == .auto {
                HStack(spacing: 10) {
                  Text("Preview Path")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                  Spacer(minLength: 8)
                  Picker("Preview Path", selection: $previewPath) {
                    Text("USB Wired").tag(PreviewPath.usb)
                    Text("Home Wi-Fi").tag(PreviewPath.wifi)
                    Text("Remote").tag(PreviewPath.away)
                  }
                  .pickerStyle(.segmented)
                  .labelsHidden()
                  .controlSize(.small)
                  .frame(maxWidth: 230)
                }
                .padding(.horizontal, 10)
                .padding(.vertical, 7)
                .background(.quaternary.opacity(0.32), in: .rect(cornerRadius: 8))
              }
            }
          }

          if localNetworkDeniedInAuto {
            HStack(spacing: 10) {
              Image(systemName: "exclamationmark.triangle.fill")
                .foregroundStyle(.orange)
              Text("Local Network is not allowed: Home Wi-Fi is treated as remote and uses Replace Main.")
                .font(.caption)
                .foregroundStyle(.orange)
              Spacer(minLength: 4)
              Button("Open Settings…") {
                MacPrivacyPane.localNetwork.open()
              }
              .controlSize(.small)
            }
            .padding(10)
            .background(Color.orange.opacity(0.12), in: .rect(cornerRadius: 8))
          }

          if hasEdgeSetting, let client = arrangementClient {
            Divider()

            HStack(alignment: .center, spacing: 12) {
              VStack(alignment: .leading, spacing: 2) {
                Text("Extend Display Position")
                  .font(.callout.weight(.medium))
                Text(verbatim: model.clients.count > 1
                     ? String(localized: "Saved per device for Extend mode.")
                     : String(localized: "Saved for \(client.name.isEmpty ? client.uuid : client.name) in Extend mode."))
                  .font(.caption)
                  .foregroundStyle(.secondary)
              }

              Spacer(minLength: 8)

              if model.clients.count > 1 {
                Picker("Device", selection: Binding(
                  get: { client.uuid },
                  set: { arrangementClientID = $0 }
                )) {
                  ForEach(model.clients) { item in
                    Text(verbatim: item.name.isEmpty ? item.uuid : item.name).tag(item.uuid)
                  }
                }
                .labelsHidden()
                .controlSize(.small)
                .frame(maxWidth: 150, alignment: .trailing)
              }

              Picker("Display Position", selection: Binding(
                get: { activeEdge },
                set: { edge in
                  if diagramMode == .replace {
                    selectedMode = .extend
                  }
                  Task { await model.setClientDisplayEdge(client.uuid, edge: edge) }
                }
              )) {
                Text("Left").tag(DisplayEdge.left)
                Text("Right").tag(DisplayEdge.right)
                Text("Above").tag(DisplayEdge.above)
                Text("Below").tag(DisplayEdge.below)
              }
              .pickerStyle(.segmented)
              .labelsHidden()
              .controlSize(.small)
              .frame(maxWidth: 230)
              .disabled(model.phase != .running)
            }
          }

          if let locked = lockedClientsSummary {
            HStack(spacing: 6) {
              Image(systemName: "lock.fill")
                .font(.caption2)
                .foregroundStyle(.secondary)
              Text(verbatim: locked)
                .font(.caption)
                .foregroundStyle(.secondary)
              Spacer(minLength: 6)
              Button("Devices") {
                model.selectedPage = .devices
              }
              .buttonStyle(.link)
              .font(.caption)
            }
          }
        }
      }
    }
  }
}

struct AppEditTarget: Identifiable {
  let id = UUID()
  let index: Int?
  let app: AppEntry
}

private struct AppLibraryRow: View {
  let app: AppEntry
  let canMoveUp: Bool
  let canMoveDown: Bool
  let canDelete: Bool
  let disabled: Bool
  let onMoveUp: () -> Void
  let onMoveDown: () -> Void
  let onEdit: () -> Void
  let onDelete: () -> Void

  private var commandPreview: String {
    if let first = app.detached.first, !first.isEmpty {
      return first
    }
    if !app.cmd.isEmpty {
      return app.cmd
    }
    return String(localized: "Streams your macOS desktop directly.")
  }

  private var layoutBadge: String? {
    switch app.virtualDisplayLayout {
    case "extended": String(localized: "Extend")
    case "exclusive": String(localized: "Replace Main")
    case "automatic": String(localized: "Auto")
    default: nil
    }
  }

  private var appBundlePath: String? {
    let candidates = app.detached + [app.cmd]
    for raw in candidates {
      if let range = raw.range(of: #"/[^"\n]+\.app"#, options: .regularExpression) {
        let path = String(raw[range])
        if FileManager.default.fileExists(atPath: path) {
          return path
        }
      }
    }
    return nil
  }

  var body: some View {
    HStack(alignment: .center, spacing: 12) {
      Group {
        if let path = appBundlePath {
          Image(nsImage: NSWorkspace.shared.icon(forFile: path))
            .resizable()
            .interpolation(.high)
            .frame(width: 30, height: 30)
        } else {
          Image(systemName: app.isBuiltInDesktop ? "display" : "app.dashed")
            .font(.system(size: 14, weight: .medium))
            .foregroundStyle(app.isBuiltInDesktop ? Color.accentColor : Color.secondary)
            .frame(width: 30, height: 30)
            .background(
              app.isBuiltInDesktop ? AnyShapeStyle(Color.accentColor.opacity(0.14)) : AnyShapeStyle(.quaternary),
              in: .rect(cornerRadius: 7)
            )
        }
      }
      .accessibilityHidden(true)

      VStack(alignment: .leading, spacing: 2) {
        HStack(spacing: 6) {
          Text(verbatim: app.name.isEmpty ? "Desktop" : app.name)
            .font(.callout.weight(.medium))
            .lineLimit(1)
          if let badge = layoutBadge {
            Text(verbatim: badge)
              .font(.caption2)
              .foregroundStyle(.secondary)
              .padding(.horizontal, 6)
              .padding(.vertical, 1.5)
              .background(.quaternary.opacity(0.65), in: .capsule)
          }
        }
        Text(verbatim: commandPreview)
          .font(.caption)
          .foregroundStyle(.secondary)
          .lineLimit(1)
          .truncationMode(.middle)
      }

      Spacer(minLength: 8)

      HStack(spacing: 4) {
        if canMoveUp || canMoveDown {
          Button(action: onMoveUp) {
            Image(systemName: "chevron.up")
              .font(.caption2.weight(.semibold))
          }
          .buttonStyle(.borderless)
          .disabled(!canMoveUp)
          .help("Move Up")

          Button(action: onMoveDown) {
            Image(systemName: "chevron.down")
              .font(.caption2.weight(.semibold))
          }
          .buttonStyle(.borderless)
          .disabled(!canMoveDown)
          .help("Move Down")
        }

        Button("Edit…", action: onEdit)
          .controlSize(.small)
          .disabled(disabled)

        if canDelete {
          Button(role: .destructive, action: onDelete) {
            Image(systemName: "trash")
              .font(.caption)
              .foregroundStyle(.secondary)
          }
          .buttonStyle(.borderless)
          .disabled(disabled)
          .help("Remove")
        }
      }
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 10)
  }
}

struct AppEditorSheet: View {
  let model: AppModel
  let target: AppEditTarget
  @Environment(\.dismiss) private var dismiss

  @State private var name: String
  @State private var detachedCommand: String
  @State private var primaryCommand: String
  @State private var workingDir: String
  @State private var layout: String
  @State private var prepCmds: [AppPrepCommand]
  @State private var terminateOnPause: Bool
  @State private var excludeGlobalPrep: Bool
  @State private var saving = false

  init(model: AppModel, target: AppEditTarget) {
    self.model = model
    self.target = target
    _name = State(initialValue: target.app.name)
    _detachedCommand = State(initialValue: target.app.detached.joined(separator: "\n"))
    _primaryCommand = State(initialValue: target.app.cmd)
    _workingDir = State(initialValue: target.app.workingDir)
    _layout = State(initialValue: target.app.virtualDisplayLayout ?? "")
    _prepCmds = State(initialValue: target.app.prepCmds)
    _terminateOnPause = State(initialValue: target.app.terminateOnPause)
    _excludeGlobalPrep = State(initialValue: target.app.excludeGlobalPrepCmd)
  }

  private var isValid: Bool {
    !name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 14) {
      HStack {
        Text(target.index == nil ? String(localized: "Add App") : String(localized: "Edit App"))
          .font(.headline)
        Spacer()
        Button("Choose .app…") {
          pickMacApplication()
        }
        .controlSize(.small)
      }

      Form {
        Section("Application") {
          TextField(String(localized: "App Name"), text: $name)
          TextField(String(localized: "Launch Command"), text: $detachedCommand,
                    prompt: Text(verbatim: #"open -a "/Applications/Safari.app""#), axis: .vertical)
            .lineLimit(2...5)
          TextField(String(localized: "Working Directory"), text: $workingDir,
                    prompt: Text(verbatim: "/Users/name"))
          Picker("Display Layout", selection: $layout) {
            Text("Unset").tag("")
            Text("Auto").tag("automatic")
            Text("Extend").tag("extended")
            Text("Replace Main").tag("exclusive")
          }
        }

        Section("Advanced") {
          TextField(String(localized: "Foreground Command"), text: $primaryCommand)
          ForEach(Array(prepCmds.enumerated()), id: \.element.id) { idx, _ in
            VStack(alignment: .leading, spacing: 6) {
              HStack {
                TextField(String(localized: "Before Launch Command"), text: Binding(
                  get: { prepCmds.indices.contains(idx) ? prepCmds[idx].doCmd : "" },
                  set: { if prepCmds.indices.contains(idx) { prepCmds[idx].doCmd = $0 } }
                ))
                Button(role: .destructive) {
                  prepCmds.remove(at: idx)
                } label: {
                  Image(systemName: "minus.circle")
                    .foregroundStyle(.secondary)
                }
                .buttonStyle(.borderless)
                .help("Remove")
              }
              TextField(String(localized: "After Exit Command"), text: Binding(
                get: { prepCmds.indices.contains(idx) ? prepCmds[idx].undoCmd : "" },
                set: { if prepCmds.indices.contains(idx) { prepCmds[idx].undoCmd = $0 } }
              ))
            }
          }
          Button {
            prepCmds.append(AppPrepCommand())
          } label: {
            Label("Add Prep Command Pair", systemImage: "plus")
          }
          .controlSize(.small)
          Toggle("End App When Paused", isOn: $terminateOnPause)
          Toggle("Skip Global Prep Commands", isOn: $excludeGlobalPrep)
        }
      }
      .formStyle(.grouped)
      .frame(height: 390)

      HStack {
        Button("Cancel") { dismiss() }
          .keyboardShortcut(.cancelAction)
        Spacer()
        if saving {
          ProgressView().controlSize(.small).padding(.trailing, 4)
        }
        Button("Save") { save() }
          .buttonStyle(.borderedProminent)
          .keyboardShortcut(.defaultAction)
          .disabled(!isValid || saving)
      }
    }
    .padding(20)
    .frame(width: 500)
  }

  private func pickMacApplication() {
    let panel = NSOpenPanel()
    panel.allowedContentTypes = [.applicationBundle]
    panel.allowsMultipleSelection = false
    panel.canChooseDirectories = false
    panel.directoryURL = URL(fileURLWithPath: "/Applications")
    guard panel.runModal() == .OK, let url = panel.url else { return }
    let bundle = Bundle(url: url)
    let bundleName = (bundle?.object(forInfoDictionaryKey: "CFBundleDisplayName") as? String)
      ?? (bundle?.object(forInfoDictionaryKey: "CFBundleName") as? String)
      ?? url.deletingPathExtension().lastPathComponent
    if name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
      name = bundleName
    }
    let escaped = url.path.replacingOccurrences(of: "\"", with: "\\\"")
    detachedCommand = "open -a \"\(escaped)\""
  }

  private func save() {
    saving = true
    var updated = target.app
    updated.name = name.trimmingCharacters(in: .whitespacesAndNewlines)
    updated.detached = detachedCommand
      .split(whereSeparator: \.isNewline)
      .map { $0.trimmingCharacters(in: .whitespacesAndNewlines) }
      .filter { !$0.isEmpty }
    updated.cmd = primaryCommand.trimmingCharacters(in: .whitespacesAndNewlines)
    updated.workingDir = workingDir.trimmingCharacters(in: .whitespacesAndNewlines)
    updated.virtualDisplayLayout = layout.isEmpty ? nil : layout
    updated.prepCmds = prepCmds
      .map {
        AppPrepCommand(
          doCmd: $0.doCmd.trimmingCharacters(in: .whitespacesAndNewlines),
          undoCmd: $0.undoCmd.trimmingCharacters(in: .whitespacesAndNewlines)
        )
      }
      .filter { !$0.doCmd.isEmpty || !$0.undoCmd.isEmpty }
    updated.terminateOnPause = terminateOnPause
    updated.excludeGlobalPrepCmd = excludeGlobalPrep

    Task {
      let ok = await model.saveApp(updated, index: target.index)
      saving = false
      if ok { dismiss() }
    }
  }
}

private struct MacAppScannerSheet: View {
  let model: AppModel
  @Environment(\.dismiss) private var dismiss
  @State private var discovered: [DiscoveredMacApp] = []
  @State private var loading = true
  @State private var query = ""
  @State private var addingIDs = Set<String>()

  private var filtered: [DiscoveredMacApp] {
    let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
    guard !trimmed.isEmpty else { return discovered }
    return discovered.filter { $0.name.localizedCaseInsensitiveContains(trimmed) }
  }

  private func isAlreadyAdded(_ app: DiscoveredMacApp) -> Bool {
    model.apps.contains { existing in
      existing.name.caseInsensitiveCompare(app.name) == .orderedSame ||
        existing.detached.contains { $0.contains(app.bundleURL.path) }
    }
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 14) {
      HStack {
        VStack(alignment: .leading, spacing: 2) {
          Text("Scan Mac Apps")
            .font(.headline)
          Text("Add installed applications from /Applications directly to VoidLink.")
            .font(.caption)
            .foregroundStyle(.secondary)
        }
        Spacer()
      }

      HStack(spacing: 6) {
        Image(systemName: "magnifyingglass")
          .foregroundStyle(.secondary)
          .font(.caption)
        TextField(String(localized: "Filter apps"), text: $query)
          .textFieldStyle(.plain)
          .font(.callout)
      }
      .padding(.horizontal, 9)
      .padding(.vertical, 6)
      .background(.quaternary.opacity(0.6), in: .rect(cornerRadius: 8))

      if loading {
        HStack {
          Spacer()
          ProgressView().controlSize(.small)
          Spacer()
        }
        .frame(height: 300)
      } else {
        ScrollView {
          SurfaceCard(padding: 0) {
            ForEach(Array(filtered.enumerated()), id: \.element.id) { idx, item in
              if idx > 0 {
                Divider().padding(.leading, 14)
              }
              let added = isAlreadyAdded(item)
              HStack(spacing: 10) {
                Image(nsImage: NSWorkspace.shared.icon(forFile: item.bundleURL.path))
                  .resizable()
                  .interpolation(.high)
                  .frame(width: 26, height: 26)
                VStack(alignment: .leading, spacing: 1) {
                  Text(verbatim: item.name)
                    .font(.callout.weight(.medium))
                    .lineLimit(1)
                  Text(verbatim: item.bundleURL.path)
                    .font(.caption2)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                    .truncationMode(.middle)
                }
                Spacer(minLength: 8)
                if added {
                  Label("Added", systemImage: "checkmark")
                    .font(.caption)
                    .foregroundStyle(.green)
                } else {
                  Button("Add") {
                    addingIDs.insert(item.id)
                    let entry = AppEntry(name: item.name, detached: [item.launchCommand])
                    Task {
                      await model.saveApp(entry, index: nil)
                      addingIDs.remove(item.id)
                    }
                  }
                  .controlSize(.small)
                  .disabled(addingIDs.contains(item.id))
                }
              }
              .padding(.horizontal, 12)
              .padding(.vertical, 8)
            }
          }
        }
        .frame(height: 320)
      }

      HStack {
        Spacer()
        Button("Done") { dismiss() }
          .buttonStyle(.borderedProminent)
          .keyboardShortcut(.defaultAction)
      }
    }
    .padding(20)
    .frame(width: 480)
    .task {
      let found = await Task.detached { MacAppScanner.scan() }.value
      discovered = found
      loading = false
    }
  }
}
