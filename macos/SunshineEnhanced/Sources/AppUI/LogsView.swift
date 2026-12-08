import AppKit
import HostKit
import SwiftUI
import UniformTypeIdentifiers

/// Live log viewer with level filtering, search, auto-follow toggle, raw copy, sanitized ZIP
/// export, and Finder folder shortcut.
public struct LogsView: View {
  enum FilterLevel: String, CaseIterable, Identifiable {
    case all, info, warning, error
    var id: String { rawValue }

    var minLevel: LogEntry.Level {
      switch self {
      case .all: .verbose
      case .info: .info
      case .warning: .warning
      case .error: .error
      }
    }
  }

  let model: AppModel
  @State private var filterLevel: FilterLevel = .all
  @State private var searchQuery = ""
  @State private var following = true
  @State private var selectedID: Int?
  @State private var copied = false
  @State private var exporting = false

  public init(model: AppModel) {
    self.model = model
  }

  private var filteredEntries: [LogEntry] {
    let query = searchQuery.trimmingCharacters(in: .whitespacesAndNewlines)
    return model.logEntries.filter { entry in
      guard entry.level >= filterLevel.minLevel else { return false }
      guard !query.isEmpty else { return true }
      return entry.rawLine.localizedCaseInsensitiveContains(query)
    }
  }

  private var currentMinLogLevel: String {
    let raw = model.config?.minLogLevel ?? "info"
    if ["verbose", "debug", "info", "warning", "error"].contains(raw) {
      return raw
    }
    return "info"
  }

  public var body: some View {
    VStack(spacing: 0) {
      controlsBar
      Divider()
      metadataBar
      Divider()
      logViewport
    }
    .onAppear { model.logsSurfaceAppeared() }
    .onDisappear { model.logsSurfaceDisappeared() }
  }

  private var controlsBar: some View {
    HStack(spacing: 8) {
      Picker("Log Level", selection: $filterLevel) {
        Text("All").tag(FilterLevel.all)
        Text("Info+").tag(FilterLevel.info)
        Text("Warn+").tag(FilterLevel.warning)
        Text("Error").tag(FilterLevel.error)
      }
      .pickerStyle(.segmented)
      .labelsHidden()
      .controlSize(.small)
      .frame(width: 186)

      HStack(spacing: 5) {
        Image(systemName: "magnifyingglass")
          .foregroundStyle(.secondary)
          .font(.caption)
        TextField(String(localized: "Filter logs"), text: $searchQuery)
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
      .padding(.horizontal, 8)
      .padding(.vertical, 4)
      .background(.quaternary.opacity(0.6), in: .rect(cornerRadius: 7))
      .frame(minWidth: 96, maxWidth: 180)

      Spacer(minLength: 4)

      Button {
        following.toggle()
      } label: {
        Label(following ? String(localized: "Following") : String(localized: "Paused"),
              systemImage: following ? "arrow.down.to.line" : "pause")
      }
      .controlSize(.small)
      .tint(following ? .accentColor : nil)

      Button {
        copyVisibleOrSelected()
      } label: {
        Image(systemName: copied ? "checkmark" : "doc.on.doc")
      }
      .controlSize(.small)
      .disabled(filteredEntries.isEmpty)
      .help(copied ? String(localized: "Copied") : String(localized: "Copy"))

      Button {
        exportLogsArchive()
      } label: {
        Label("Export ZIP…", systemImage: "square.and.arrow.up")
      }
      .controlSize(.small)
      .disabled(model.phase != .running || exporting)

      Button {
        revealLogsFolder()
      } label: {
        Image(systemName: "folder")
      }
      .controlSize(.small)
      .help("Reveal Logs Folder in Finder")
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 9)
    .background(Color(nsColor: .windowBackgroundColor))
  }

  private var metadataBar: some View {
    let levelDisabled = model.phase != .running || model.config == nil
    return HStack(spacing: 8) {
      HStack(spacing: 6) {
        Text("Service Log Level")
          .fixedSize()
        Picker("Service Log Level", selection: Binding(
          get: { currentMinLogLevel },
          set: { level in Task { await model.setMinLogLevel(level) } }
        )) {
          if currentMinLogLevel == "verbose" {
            Text("Verbose").tag("verbose")
          }
          Text("Debug").tag("debug")
          Text("Info").tag("info")
          Text("Warning").tag("warning")
          Text("Error").tag("error")
        }
        .labelsHidden()
        .controlSize(.small)
        .fixedSize()
        .disabled(levelDisabled)
      }
      Text(verbatim: "·")
        .foregroundStyle(.tertiary)
      Text("\(filteredEntries.count) of \(model.logEntries.count) lines")
        .monospacedDigit()
        .fixedSize()
      Spacer(minLength: 6)
      if selectedID != nil {
        Button("Clear Selection") {
          selectedID = nil
        }
        .buttonStyle(.link)
        .fixedSize()
      } else {
        Text("Copy copies raw text; Export ZIP is sanitized for sharing.")
          .foregroundStyle(.tertiary)
          .lineLimit(1)
          .truncationMode(.tail)
      }
    }
    .font(.caption)
    .foregroundStyle(.secondary)
    .padding(.horizontal, 14)
    .padding(.vertical, 6)
    .background(Color(nsColor: .underPageBackgroundColor).opacity(0.5))
  }

  @ViewBuilder private var logViewport: some View {
    if filteredEntries.isEmpty {
      ContentUnavailableView {
        Label(model.logEntries.isEmpty ? String(localized: "No Log Entries Yet") : String(localized: "No Matching Logs"),
              systemImage: "doc.text.magnifyingglass")
      } description: {
        if model.phase != .running {
          Text("Start the service to stream live logs.")
        } else if !searchQuery.isEmpty || filterLevel != .all {
          Text("Try lowering the level filter or clearing the search query.")
        } else {
          Text("New log output from the service will appear here automatically.")
        }
      }
      .frame(maxWidth: .infinity, maxHeight: .infinity)
    } else {
      ScrollViewReader { proxy in
        ScrollView {
          LazyVStack(alignment: .leading, spacing: 0) {
            ForEach(Array(filteredEntries.enumerated()), id: \.element.id) { index, entry in
              LogEntryRow(
                entry: entry,
                isEven: index.isMultiple(of: 2),
                isSelected: selectedID == entry.id
              )
              .id(entry.id)
              .simultaneousGesture(TapGesture().onEnded {
                selectedID = (selectedID == entry.id) ? nil : entry.id
              })
            }
          }
          .padding(.vertical, 4)
        }
        .background(Color(nsColor: .textBackgroundColor))
        .onScrollGeometryChange(for: Bool.self) { geo in
          guard geo.contentSize.height > geo.containerSize.height + 12 else { return true }
          let distanceFromBottom = geo.contentSize.height - (geo.contentOffset.y + geo.containerSize.height)
          return distanceFromBottom <= 28
        } action: { wasAtBottom, isAtBottom in
          if wasAtBottom && !isAtBottom && following {
            following = false
          }
        }
        .onChange(of: filteredEntries.last?.id) { _, lastID in
          guard following, let lastID else { return }
          proxy.scrollTo(lastID, anchor: .bottom)
        }
        .onChange(of: following) { _, isFollowing in
          guard isFollowing, let lastID = filteredEntries.last?.id else { return }
          proxy.scrollTo(lastID, anchor: .bottom)
        }
      }
    }
  }

  private func copyVisibleOrSelected() {
    let text: String
    if let selectedID, let entry = filteredEntries.first(where: { $0.id == selectedID }) {
      text = entry.rawLine
    } else {
      text = filteredEntries.map(\.rawLine).joined(separator: "\n")
    }
    guard !text.isEmpty else { return }
    copyToPasteboard(text)
    copied = true
    Task {
      try? await Task.sleep(for: .seconds(1.5))
      copied = false
    }
  }

  private func exportLogsArchive() {
    exporting = true
    Task {
      defer { exporting = false }
      guard let data = await model.exportLogsZip() else { return }
      let panel = NSSavePanel()
      panel.allowedContentTypes = [.zip]
      panel.nameFieldStringValue = "sunshine-enhanced-logs.zip"
      guard panel.runModal() == .OK, let destination = panel.url else { return }
      do {
        try data.write(to: destination, options: .atomic)
      } catch {
        model.setNotice(String(localized: "Couldn't save the diagnostics archive."))
      }
    }
  }

  private func revealLogsFolder() {
    let configDir = AppLanguage.serviceConfigFile(environment: ProcessInfo.processInfo.environment).deletingLastPathComponent()
    let logsDir = configDir.appending(path: "logs")
    let target = FileManager.default.fileExists(atPath: logsDir.path) ? logsDir : configDir
    NSWorkspace.shared.open(target)
  }
}

private struct LogEntryRow: View {
  let entry: LogEntry
  let isEven: Bool
  let isSelected: Bool

  private var levelColor: Color {
    switch entry.level {
    case .verbose, .debug: .secondary
    case .info: .blue
    case .warning: .orange
    case .error, .fatal: .red
    }
  }

  var body: some View {
    HStack(alignment: .firstTextBaseline, spacing: 10) {
      if !entry.time.isEmpty {
        Text(verbatim: entry.time)
          .font(.system(size: 11, design: .monospaced))
          .foregroundStyle(.tertiary)
          .frame(width: 84, alignment: .leading)
      }

      Text(verbatim: entry.level.badge)
        .font(.system(size: 10, weight: .semibold, design: .monospaced))
        .foregroundStyle(levelColor)
        .padding(.horizontal, 5)
        .padding(.vertical, 1)
        .background(levelColor.opacity(0.13), in: .rect(cornerRadius: 4))
        .frame(width: 48, alignment: .leading)

      Text(verbatim: entry.message)
        .font(.system(size: 11.5, design: .monospaced))
        .foregroundStyle(.primary)
        .textSelection(.enabled)
        .frame(maxWidth: .infinity, alignment: .leading)
    }
    .padding(.horizontal, 14)
    .padding(.vertical, 4)
    .background(
      isSelected
        ? Color.accentColor.opacity(0.16)
        : (isEven ? Color.clear : Color.primary.opacity(0.025))
    )
    .contentShape(.rect)
  }
}
