import AppKit
import HostKit
import SwiftUI
import UniformTypeIdentifiers

/// Manage launch entries in the same order as the service.
public struct AppsView: View {
  let model: AppModel
  @AppStorage("gridAppLibrary") private var useGrid = false
  @State private var reordering = false
  @State private var searchQuery = ""
  @State private var editingTarget: AppEditTarget?
  @State private var showingScanner = false
  @State private var showingGlobalCommands = false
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

  private var hasAllBuiltInDesktops: Bool {
    model.hasSystemDesktop && model.hasExtendDesktop && model.hasReplaceDesktop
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
        PageHeading(title: "Apps") {
          Picker("Library View", selection: $useGrid) {
            Label("List", systemImage: "list.bullet").tag(false)
            Label("Grid", systemImage: "square.grid.2x2").tag(true)
          }
          .pickerStyle(.segmented)
          .labelsHidden()
          .fixedSize()
        }

        VStack(alignment: .leading, spacing: 14) {
          headerBar.disabled(!model.appsLoaded || reordering)

          if !model.appsLoaded {
            ContentUnavailableView {
              Label("App library unavailable", systemImage: "square.grid.2x2")
            } description: {
              Text("Check that the service is running.")
            }
          } else if model.apps.isEmpty {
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
            if useGrid {
              LazyVGrid(columns: [GridItem(.adaptive(minimum: 160), spacing: 12)], spacing: 12) {
                ForEach(indexedApps, id: \.app.id) { item in
                  entry(item)
                }
              }
            } else {
              SurfaceCard(padding: 0) {
                ForEach(Array(indexedApps.enumerated()), id: \.element.app.id) { offset, item in
                  if offset > 0 { Divider().padding(.leading, 58) }
                  entry(item)
                }
              }
            }
          }

          if model.appsLoaded, searchQuery.isEmpty, let config = model.config {
            globalCommandsRow(count: config.globalPrepCmds.count)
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
    .sheet(isPresented: $showingGlobalCommands) {
      GlobalPrepCommandsSheet(model: model)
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

  @ViewBuilder private func entry(_ item: (index: Int, app: AppEntry)) -> some View {
    let row = AppLibraryRow(
      app: item.app, grid: useGrid,
      canMoveUp: canReorder && item.index > 0,
      canMoveDown: canReorder && item.index < model.apps.count - 1,
      canDelete: model.apps.count > 1,
      disabled: model.phase != .running || reordering,
      onMoveUp: { moveApp(from: item.index, to: item.index - 1) },
      onMoveDown: { moveApp(from: item.index, to: item.index + 1) },
      onEdit: { editingTarget = AppEditTarget(index: item.index, app: item.app) },
      onDelete: { pendingDelete = item }
    )
    if canReorder, !reordering {
      row.draggable("sunshine-app:" + item.app.uuid)
        .dropDestination(for: String.self) { values, _ in
          guard values.count == 1, canReorder, !reordering,
                let source = model.apps.firstIndex(where: { "sunshine-app:" + $0.uuid == values[0] }),
                let target = model.apps.firstIndex(where: { $0.uuid == item.app.uuid }),
                source != target else { return false }
          moveApp(from: source, to: target)
          return true
        }
    } else {
      row
    }
  }

  private func globalCommandsRow(count: Int) -> some View {
    SurfaceCard(padding: 0) {
      HStack(spacing: 12) {
        Image(systemName: "terminal")
          .foregroundStyle(.secondary)
          .frame(width: 32)
        VStack(alignment: .leading, spacing: 2) {
          Text("Global Prep Commands")
          Text("Commands that run before and after every app")
            .font(.caption)
            .foregroundStyle(.secondary)
        }
        Spacer()
        if count > 0 {
          Text(verbatim: "\(count)").foregroundStyle(.secondary).font(.callout)
        }
        Button("Edit…") { showingGlobalCommands = true }
          .controlSize(.small)
          .disabled(model.phase != .running)
      }
      .padding(.horizontal, 16)
      .padding(.vertical, 10)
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

      if model.appsLoaded && !model.apps.isEmpty && !hasAllBuiltInDesktops {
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
    Task {
      await model.restoreMissingBuiltInDesktops()
      restoring = false
    }
  }

  private func moveApp(from source: Int, to destination: Int) {
    guard source >= 0, destination >= 0, source < model.apps.count, destination < model.apps.count else { return }
    var order = model.apps.map(\.uuid)
    let moved = order.remove(at: source)
    order.insert(moved, at: destination)
    reordering = true
    Task {
      await model.reorderApps(uuids: order)
      reordering = false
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
  let grid: Bool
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

  private var fallbackIcon: String {
    switch app.desktopMode {
    case "extended": "display.2"
    case "exclusive": "ipad.landscape"
    case "automatic": "display"
    default: "app"
    }
  }

  private var icon: some View {
    Group {
      if let path = AppCover.bundlePath(in: app.detached + [app.cmd]), let image = AppCover.icon(at: path) {
        Image(nsImage: image)
          .resizable()
          .interpolation(.high)
          .frame(width: grid ? 42 : 32, height: grid ? 42 : 32)
      } else {
        Image(systemName: fallbackIcon)
          .font(.system(size: grid ? 20 : 15, weight: .medium))
          .foregroundStyle(app.isBuiltInDesktop ? Color.accentColor : Color.secondary)
          .frame(width: grid ? 42 : 32, height: grid ? 42 : 32)
          .background(
            app.isBuiltInDesktop ? AnyShapeStyle(Color.accentColor.opacity(0.14)) : AnyShapeStyle(.quaternary),
            in: .rect(cornerRadius: 7)
          )
      }
    }
    .accessibilityHidden(true)
  }

  private var actions: some View {
    Menu {
      Button("Edit…", action: onEdit)
      if canMoveUp || canMoveDown {
        Button("Move Up", action: onMoveUp).disabled(!canMoveUp)
        Button("Move Down", action: onMoveDown).disabled(!canMoveDown)
      }
      if canDelete {
        Divider()
        Button("Remove", role: .destructive, action: onDelete)
      }
    } label: {
      Image(systemName: "ellipsis.circle").font(.title3)
    }
    .menuStyle(.borderlessButton)
    .menuIndicator(.hidden)
    .fixedSize()
    .accessibilityLabel(Text("App Actions"))
    .disabled(disabled)
  }

  var body: some View {
    let title = app.name.isEmpty ? "Desktop" : app.name
    let subtitle = layoutBadge ?? (app.isBuiltInDesktop ? String(localized: "Desktop") : String(localized: "App"))
    Group {
      if grid {
        SurfaceCard(padding: 12) {
          Button(action: onEdit) {
            VStack(spacing: 6) {
              icon.padding(.bottom, 4)
              Text(verbatim: title).font(.headline).lineLimit(1)
              Text(verbatim: subtitle).font(.caption).foregroundStyle(.secondary)
            }
            .frame(maxWidth: .infinity)
            .padding(.vertical, 8)
            .contentShape(.rect)
          }
          .buttonStyle(.plain)
          .disabled(disabled)
          .overlay(alignment: .topTrailing) { actions }
        }
      } else {
        HStack(spacing: 12) {
          if canMoveUp || canMoveDown {
            Image(systemName: "line.3.horizontal").foregroundStyle(.tertiary).help("Drag to reorder")
          }
          icon
          Text(verbatim: title).font(.body.weight(.medium)).lineLimit(1)
          Spacer()
          Text(verbatim: subtitle).foregroundStyle(.secondary).font(.callout)
          Button("Edit…", action: onEdit).controlSize(.small).disabled(disabled)
          actions
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 11)
        .contentShape(.rect)
      }
    }
    .help(commandPreview)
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
  @State private var skipDeviceCommands: Bool
  /// The cover the entry has now, as the service serves it.
  @State private var savedCover: NSImage?
  @State private var coverChange: CoverChange?
  @State private var coverError = false
  @State private var saving = false

  private enum CoverChange {
    /// A new cover, as PNG data.
    case new(Data)
    /// Back to the cover the entry comes with: the bundled one for a desktop, none for an app.
    case reset
  }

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
    _skipDeviceCommands = State(initialValue: !target.app.allowClientCommands)
  }

  private var isValid: Bool {
    !name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
  }

  private var bundlePath: String? {
    AppCover.bundlePath(in: detachedCommand.split(whereSeparator: \.isNewline).map(String.init) + [primaryCommand])
  }

  private var shownCover: NSImage? {
    switch coverChange {
    case .new(let data): NSImage(data: data)
    case .reset: nil
    case nil: savedCover
    }
  }

  /// The image the entry comes with. Desktops have one in the app bundle.
  private var defaultImagePath: String {
    switch target.app.desktopMode {
    case "automatic": "desktop-auto.png"
    case "extended": "desktop-extend.png"
    case "exclusive": "desktop-replace.png"
    default: ""
    }
  }

  private var canResetCover: Bool {
    switch coverChange {
    case .new: true
    case .reset: false
    case nil: target.app.imagePath != defaultImagePath
    }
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

        Section("Cover") {
          coverRow
        }

        Section("Advanced") {
          TextField(String(localized: "Foreground Command"), text: $primaryCommand)
          PrepCommandRows(commands: $prepCmds)
          Toggle("End App When Paused", isOn: $terminateOnPause)
          Toggle("Skip Global Prep Commands", isOn: $excludeGlobalPrep)
          Toggle("Skip Device Commands", isOn: $skipDeviceCommands)
        }
      }
      .formStyle(.grouped)
      .frame(height: 450)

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
    .task {
      savedCover = await model.appCover(for: target.app).flatMap(NSImage.init(data:))
    }
  }

  private var coverRow: some View {
    HStack(spacing: 14) {
      Group {
        if let shownCover {
          Image(nsImage: shownCover).resizable().scaledToFill()
        } else {
          Image(systemName: "photo")
            .font(.title2)
            .foregroundStyle(.tertiary)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(.quaternary)
        }
      }
      .frame(width: 60, height: 80)
      .clipShape(.rect(cornerRadius: 6))
      .accessibilityHidden(true)

      VStack(alignment: .leading, spacing: 8) {
        HStack(spacing: 8) {
          Button("Choose Image…") { pickCover() }
          Button("Use App Icon") {
            if let bundlePath { useIcon(ofAppAt: bundlePath) }
          }
          .disabled(bundlePath == nil)
          if canResetCover {
            Button("Reset") {
              coverChange = .reset
              coverError = false
            }
          }
        }
        .controlSize(.small)
        if coverError {
          Text("Couldn't read that image.")
            .font(.caption)
            .foregroundStyle(.red)
        } else {
          Text("Shown in VoidLink's app list. Portrait images, 3:4, fit best.")
            .font(.caption)
            .foregroundStyle(.secondary)
        }
      }
    }
  }

  private func pickCover() {
    let panel = NSOpenPanel()
    panel.allowedContentTypes = [.image]
    panel.allowsMultipleSelection = false
    panel.canChooseDirectories = false
    guard panel.runModal() == .OK, let url = panel.url else { return }
    let data = AppCover.png(fromImageAt: url)
    coverError = data == nil
    if let data { coverChange = .new(data) }
  }

  private func useIcon(ofAppAt path: String) {
    let data = AppCover.png(forAppAt: path)
    coverError = data == nil
    if let data { coverChange = .new(data) }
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
    // An entry without a cover of its own gets the app's icon.
    if target.app.imagePath.isEmpty, coverChange == nil {
      useIcon(ofAppAt: url.path)
    }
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
    updated.prepCmds = prepCmds.trimmed
    updated.terminateOnPause = terminateOnPause
    updated.excludeGlobalPrepCmd = excludeGlobalPrep
    updated.allowClientCommands = !skipDeviceCommands
    var cover: Data?
    switch coverChange {
    case .new(let data): cover = data
    case .reset: updated.imagePath = defaultImagePath
    case nil: break
    }

    Task {
      let ok = await model.saveApp(updated, index: target.index, cover: cover)
      saving = false
      if ok { dismiss() }
    }
  }
}

extension [AppPrepCommand] {
  /// The commands without surrounding blanks, and without pairs left empty.
  fileprivate var trimmed: [AppPrepCommand] {
    map {
      AppPrepCommand(
        doCmd: $0.doCmd.trimmingCharacters(in: .whitespacesAndNewlines),
        undoCmd: $0.undoCmd.trimmingCharacters(in: .whitespacesAndNewlines)
      )
    }
    .filter { !$0.doCmd.isEmpty || !$0.undoCmd.isEmpty }
  }
}

/// Form rows that edit pairs of commands: one run before launch, one after exit.
private struct PrepCommandRows: View {
  @Binding var commands: [AppPrepCommand]
  @State private var shortcuts: [String] = []

  var body: some View {
    ForEach(Array(commands.enumerated()), id: \.element.id) { idx, _ in
      VStack(alignment: .leading, spacing: 6) {
        HStack {
          CommandField(title: "Before Launch Command", text: Binding(
            get: { commands.indices.contains(idx) ? commands[idx].doCmd : "" },
            set: { if commands.indices.contains(idx) { commands[idx].doCmd = $0 } }
          ), shortcuts: shortcuts)
          Button(role: .destructive) {
            commands.remove(at: idx)
          } label: {
            Image(systemName: "minus.circle")
              .foregroundStyle(.secondary)
          }
          .buttonStyle(.borderless)
          .help("Remove")
        }
        CommandField(title: "After Exit Command", text: Binding(
          get: { commands.indices.contains(idx) ? commands[idx].undoCmd : "" },
          set: { if commands.indices.contains(idx) { commands[idx].undoCmd = $0 } }
        ), shortcuts: shortcuts)
      }
    }
    Button {
      commands.append(AppPrepCommand())
    } label: {
      Label("Add Prep Command Pair", systemImage: "plus")
    }
    .controlSize(.small)
    .task { shortcuts = await ShortcutCommand.names() }
  }
}

/// Edit the commands that run before and after every app (`global_prep_cmd`).
struct GlobalPrepCommandsSheet: View {
  let model: AppModel
  @Environment(\.dismiss) private var dismiss
  @State private var commands: [AppPrepCommand]
  @State private var saving = false

  init(model: AppModel) {
    self.model = model
    let saved = model.config?.globalPrepCmds ?? []
    _commands = State(initialValue: saved.isEmpty ? [AppPrepCommand()] : saved)
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 14) {
      VStack(alignment: .leading, spacing: 4) {
        Text("Global Prep Commands")
          .font(.headline)
        Text("Run before and after every app, desktops included, unless the app skips them. The stream waits for commands before launch, and doesn't start if one fails.")
          .font(.caption)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
      }

      Form {
        Section {
          PrepCommandRows(commands: $commands)
        } footer: {
          CommandHint()
        }
      }
      .formStyle(.grouped)
      .frame(height: 260)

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
          .disabled(saving || model.phase != .running)
      }
    }
    .padding(20)
    .frame(width: 500)
  }

  private func save() {
    saving = true
    Task {
      let ok = await model.setGlobalPrepCommands(commands.trimmed)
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
                Group {
                  if let image = AppCover.icon(at: item.bundleURL.path) {
                    Image(nsImage: image).resizable().interpolation(.high)
                  } else {
                    Image(systemName: "app")
                  }
                }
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
                      await model.saveApp(entry, index: nil, cover: AppCover.png(forAppAt: item.bundleURL.path))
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
