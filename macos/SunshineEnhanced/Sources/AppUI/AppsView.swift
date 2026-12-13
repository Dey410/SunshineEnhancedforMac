import AppKit
import HostKit
import SwiftUI
import UniformTypeIdentifiers

/// What devices can open: a card for each entry in VoidLink's list, in the order VoidLink shows them.
public struct AppsView: View {
  let model: AppModel
  @State private var reordering = false
  @State private var searchQuery = ""
  @State private var editingTarget: AppEditTarget?
  @State private var showingAdd = false
  /// The user left the list of Mac apps to fill in an entry by hand.
  @State private var addingCustom = false
  @State private var showingGlobalCommands = false
  @State private var pendingDelete: (index: Int, app: AppEntry)?
  @State private var restoring = false
  @State private var covers: [String: NSImage] = [:]

  /// More than fit at a glance, so worth searching.
  private static let searchableCount = 10

  public init(model: AppModel) {
    self.model = model
  }

  private var query: String {
    searchQuery.trimmingCharacters(in: .whitespacesAndNewlines)
  }

  /// The entries to show, each with its place in the service's list.
  private var shownApps: [(index: Int, app: AppEntry)] {
    let query = query
    guard !query.isEmpty else { return model.appsAsDevicesShow }
    return model.appsAsDevicesShow.filter { item in
      ([item.app.name, item.app.cmd] + item.app.detached).contains { $0.localizedCaseInsensitiveContains(query) }
    }
  }

  private var hasAllBuiltInDesktops: Bool {
    model.hasSystemDesktop && model.hasExtendDesktop && model.hasReplaceDesktop
  }

  private var canReorder: Bool {
    query.isEmpty && model.apps.count > 1 && model.apps.allSatisfy { !$0.uuid.isEmpty } &&
      model.config != nil && model.phase == .running && !reordering
  }

  public var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 18) {
        heading

        if !model.appsLoaded {
          ContentUnavailableView {
            Label("App library unavailable", systemImage: "square.grid.2x2")
          } description: {
            Text("Check that the service is running.")
          }
          .frame(maxWidth: .infinity, minHeight: 380)
        } else if model.apps.isEmpty {
          ContentUnavailableView {
            Label("No apps configured", systemImage: "square.grid.2x2")
          } description: {
            Text("Restore the desktops, or add an app for devices to open.")
          } actions: {
            restoreButton.buttonStyle(.borderedProminent)
          }
          .frame(maxWidth: .infinity, minHeight: 380)
        } else {
          library
          if query.isEmpty, let config = model.config {
            GlobalCommandsCard(commands: config.globalPrepCmds, disabled: model.phase != .running) {
              showingGlobalCommands = true
            }
          }
        }
      }
      .padding(24)
      .frame(maxWidth: 1080)
      .frame(maxWidth: .infinity)
    }
    .task(id: model.apps.map(\.coverKey)) { await loadCovers() }
    .sheet(item: $editingTarget) { target in
      AppEditorSheet(model: model, target: target)
    }
    .sheet(isPresented: $showingAdd) {
      if addingCustom {
        addingCustom = false
        editingTarget = AppEditTarget(index: nil, app: AppEntry(name: ""))
      }
    } content: {
      AddAppSheet(model: model) { addingCustom = true }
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

  private var heading: some View {
    PageHeading(title: "Apps") {
      if model.appsLoaded {
        if model.apps.count >= Self.searchableCount {
          TextField("Filter apps", text: $searchQuery)
            .textFieldStyle(.roundedBorder)
            .frame(maxWidth: 200)
        }
        if !model.apps.isEmpty, !hasAllBuiltInDesktops {
          restoreButton
        }
        Button {
          showingAdd = true
        } label: {
          Label("Add App…", systemImage: "plus")
        }
        .disabled(model.phase != .running)
      }
    }
  }

  private var restoreButton: some View {
    Button("Restore Desktop") {
      restoring = true
      Task {
        await model.restoreMissingBuiltInDesktops()
        restoring = false
      }
    }
    .disabled(model.phase != .running || restoring)
  }

  @ViewBuilder private var library: some View {
    let items = shownApps
    if items.isEmpty {
      ContentUnavailableView.search(text: query)
        .frame(maxWidth: .infinity, minHeight: 280)
    } else {
      VStack(alignment: .leading, spacing: 10) {
        if model.apps.count > 1 {
          Text("VoidLink shows them in this order. Drag a card to move it.")
            .font(.callout)
            .foregroundStyle(.secondary)
        }
        LazyVGrid(columns: [GridItem(.adaptive(minimum: 290), spacing: 12)], spacing: 12) {
          ForEach(Array(items.enumerated()), id: \.element.app.id) { place, item in
            card(item, place: place, of: items.count)
          }
        }
      }
    }
  }

  @ViewBuilder private func card(_ item: (index: Int, app: AppEntry), place: Int, of count: Int) -> some View {
    let card = AppCard(
      app: item.app,
      cover: covers[item.app.coverKey],
      streamingTo: model.devices(streaming: item.app),
      disabled: model.phase != .running || reordering,
      canDelete: model.apps.count > 1,
      moveEarlier: canReorder && place > 0 ? { move(from: place, to: place - 1) } : nil,
      moveLater: canReorder && place < count - 1 ? { move(from: place, to: place + 1) } : nil,
      onEdit: { editingTarget = AppEditTarget(index: item.index, app: item.app) },
      onDelete: { pendingDelete = item }
    )
    if canReorder {
      ReorderableCard(uuid: item.app.uuid, card: card) { source in
        guard let from = model.appsAsDevicesShow.firstIndex(where: { $0.app.uuid == source }), from != place else {
          return false
        }
        move(from: from, to: place)
        return true
      }
    } else {
      card
    }
  }

  /// Move an entry to another place in the order on screen.
  private func move(from source: Int, to destination: Int) {
    var order = model.appsAsDevicesShow.map(\.app.uuid)
    guard canReorder, order.indices.contains(source), order.indices.contains(destination) else { return }
    order.insert(order.remove(at: source), at: destination)
    reordering = true
    Task {
      await model.reorderApps(uuids: order)
      reordering = false
    }
  }

  private func loadCovers() async {
    let apps = model.apps
    let keys = Set(apps.map(\.coverKey))
    covers = covers.filter { keys.contains($0.key) }
    for app in apps where covers[app.coverKey] == nil {
      guard let data = await model.appCover(for: app) else { continue }
      let image = await Task.detached { AppCover.thumbnail(of: data, maxPixels: 360) }.value
      guard !Task.isCancelled else { return }
      if let image {
        covers[app.coverKey] = NSImage(cgImage: image, size: .zero)
      }
    }
  }
}

extension AppEntry {
  /// Changes whenever the entry's cover does.
  fileprivate var coverKey: String { "\(id)|\(imagePath)" }
}

extension AppModel {
  /// The entries in the order devices show them, each with its place in the service's list.
  /// VoidLink sorts by name unless the service marks the names with their order.
  var appsAsDevicesShow: [(index: Int, app: AppEntry)] {
    let all = apps.enumerated().map { (index: $0.offset, app: $0.element) }
    guard config?.keepsAppOrder == false else { return all }
    return all.sorted {
      let order = $0.app.name.caseInsensitiveCompare($1.app.name)
      return order == .orderedSame ? $0.index < $1.index : order == .orderedAscending
    }
  }

  /// The names of the devices streaming an entry right now.
  func devices(streaming app: AppEntry) -> [String] {
    streams.filter { $0.appName == app.name }.map { deviceName(of: $0) ?? $0.appName }
  }
}

struct AppEditTarget: Identifiable {
  let id = UUID()
  let index: Int?
  let app: AppEntry
}

/// A card that can be dragged onto another to take its place.
private struct ReorderableCard: View {
  private static let prefix = "sunshine-app:"

  let uuid: String
  let card: AppCard
  /// Another entry was dropped here. Returns whether it moves.
  let onDrop: (_ uuid: String) -> Bool
  @State private var targeted = false

  var body: some View {
    card
      .overlay {
        if targeted {
          RoundedRectangle(cornerRadius: 14).strokeBorder(Color.accentColor, lineWidth: 2)
        }
      }
      .draggable(Self.prefix + uuid)
      .dropDestination(for: String.self) { values, _ in
        guard values.count == 1, values[0].hasPrefix(Self.prefix) else { return false }
        return onDrop(String(values[0].dropFirst(Self.prefix.count)))
      } isTargeted: {
        targeted = $0
      }
  }
}

/// One entry: the cover devices show, what opening it does, and whether a device has it open.
private struct AppCard: View {
  let app: AppEntry
  let cover: NSImage?
  let streamingTo: [String]
  let disabled: Bool
  let canDelete: Bool
  let moveEarlier: (() -> Void)?
  let moveLater: (() -> Void)?
  let onEdit: () -> Void
  let onDelete: () -> Void
  @State private var hovered = false

  private var title: String { app.name.isEmpty ? String(localized: "Desktop") : app.name }
  private var bundlePath: String? { AppCover.bundlePath(in: app.detached + [app.cmd]) }

  private var detail: String {
    if app.isBuiltInDesktop {
      return Formatting.layoutDetail(app.desktopMode) ?? String(localized: "Streams your macOS desktop directly.")
    }
    guard let command = ([app.cmd] + app.detached).first(where: { !$0.isEmpty }) else {
      return String(localized: "Streams your macOS desktop directly.")
    }
    guard let bundlePath else { return command }
    let opened = FileManager.default.displayName(atPath: bundlePath)
    return String(localized: "Opens \(opened) on this Mac.")
  }

  /// What sets the entry apart, beyond what opening it does.
  private var traits: [(symbol: String, text: String)] {
    var traits: [(symbol: String, text: String)] = []
    if !app.isBuiltInDesktop, let layout = Formatting.layout(app.virtualDisplayLayout ?? "") {
      traits.append(("display", layout))
    }
    let count = app.prepCmds.count
    if count > 0 {
      traits.append(("terminal", String(localized: "Command pairs: \(count)")))
    }
    return traits
  }

  var body: some View {
    HStack(alignment: .top, spacing: 14) {
      artwork
      VStack(alignment: .leading, spacing: 5) {
        Text(verbatim: title)
          .font(.body.weight(.semibold))
          .lineLimit(2)
          .padding(.trailing, 24)
        Text(verbatim: detail)
          .font(.callout)
          .foregroundStyle(.secondary)
          .lineLimit(3)
          .truncationMode(.middle)
        Spacer(minLength: 0)
        footer
      }
      .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    }
    .padding(12)
    .frame(height: 136)
    .background(Color.primary.opacity(hovered && !disabled ? 0.05 : 0), in: .rect(cornerRadius: 14))
    .background(Color(nsColor: .controlBackgroundColor), in: .rect(cornerRadius: 14))
    .overlay(
      RoundedRectangle(cornerRadius: 14)
        .strokeBorder(Color(nsColor: .separatorColor).opacity(0.6), lineWidth: 0.5)
    )
    .contentShape(.rect(cornerRadius: 14))
    .onHover { hovered = $0 }
    // Not a button: one would keep the card from being dragged.
    .onTapGesture { if !disabled { onEdit() } }
    .accessibilityElement(children: .combine)
    .accessibilityAddTraits(.isButton)
    .accessibilityAction { if !disabled { onEdit() } }
    .overlay(alignment: .topTrailing) { actions.padding(12) }
  }

  private var artwork: some View {
    Group {
      if let cover {
        Image(nsImage: cover).resizable().scaledToFill()
      } else {
        // Devices show their own picture for an entry without a cover.
        Group {
          if let bundlePath, let icon = AppCover.icon(at: bundlePath) {
            Image(nsImage: icon).resizable().interpolation(.high).frame(width: 48, height: 48)
          } else {
            Image(systemName: fallbackSymbol).font(.system(size: 24)).foregroundStyle(.secondary)
          }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(.quaternary.opacity(0.6))
      }
    }
    .frame(width: 84, height: 112)
    .clipShape(.rect(cornerRadius: 8))
    .accessibilityHidden(true)
  }

  private var fallbackSymbol: String {
    switch app.desktopMode {
    case "extended": "display.2"
    case "exclusive": "ipad.landscape"
    case "automatic": "display"
    default: "app"
    }
  }

  @ViewBuilder private var footer: some View {
    if !streamingTo.isEmpty {
      HStack(spacing: 5) {
        Circle().fill(.green).frame(width: 7, height: 7)
        if streamingTo.count == 1, let device = streamingTo.first {
          Text("Streaming to \(device)")
        } else {
          Text("Streaming to \(streamingTo.count) devices")
        }
      }
      .font(.caption.weight(.medium))
      .foregroundStyle(.green)
      .lineLimit(1)
    } else if !traits.isEmpty {
      HStack(spacing: 10) {
        ForEach(traits, id: \.symbol) { trait in
          HStack(spacing: 4) {
            Image(systemName: trait.symbol)
            Text(verbatim: trait.text)
          }
        }
      }
      .font(.caption)
      .foregroundStyle(.secondary)
      .lineLimit(1)
    }
  }

  private var actions: some View {
    Menu {
      Button("Edit…", action: onEdit)
      if moveEarlier != nil || moveLater != nil {
        Button("Move Earlier") { moveEarlier?() }.disabled(moveEarlier == nil)
        Button("Move Later") { moveLater?() }.disabled(moveLater == nil)
      }
      if canDelete {
        Divider()
        Button("Remove", role: .destructive, action: onDelete)
      }
    } label: {
      Image(systemName: "ellipsis.circle").foregroundStyle(.secondary)
    }
    .menuStyle(.borderlessButton)
    .menuIndicator(.hidden)
    .fixedSize()
    .help("App Actions")
    .accessibilityLabel(Text("App Actions"))
    .disabled(disabled)
  }
}

/// The commands that run around every entry.
private struct GlobalCommandsCard: View {
  let commands: [AppPrepCommand]
  let disabled: Bool
  let onEdit: () -> Void

  var body: some View {
    SurfaceCard(padding: 14) {
      HStack(spacing: 12) {
        Image(systemName: "terminal")
          .foregroundStyle(.secondary)
          .frame(width: 24)
          .accessibilityHidden(true)
        VStack(alignment: .leading, spacing: 2) {
          Text("Global Prep Commands")
          Text("Commands that run before and after every app")
            .font(.callout)
            .foregroundStyle(.secondary)
        }
        Spacer(minLength: 12)
        if !commands.isEmpty {
          Text("Command pairs: \(commands.count)")
            .font(.callout)
            .foregroundStyle(.secondary)
        }
        Button("Edit…", action: onEdit)
          .disabled(disabled)
      }
    }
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

/// Pick apps on this Mac for devices to open.
private struct AddAppSheet: View {
  let model: AppModel
  /// The user wants to fill in an entry by hand instead.
  let onCustom: () -> Void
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
          Text("Add App")
            .font(.headline)
          Text("Pick apps on this Mac to open from VoidLink.")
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
        Button("Custom Entry…") {
          onCustom()
          dismiss()
        }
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
