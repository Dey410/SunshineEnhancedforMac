import Foundation
import HostKit
import SwiftUI

/// Runs the user's Shortcuts from the commands the service starts.
enum ShortcutCommand {
  private static let tool = "/usr/bin/shortcuts"

  /// The command that runs a shortcut. Where the service splits a command, either kind of quote
  /// ends a quoted part, so both are escaped, and so are backslashes.
  static func command(for name: String) -> String {
    let escaped = name.map { #"\"'"#.contains($0) ? "\\\($0)" : String($0) }.joined()
    return "\(tool) run \"\(escaped)\""
  }

  /// The names in the Shortcuts app, or none when they can't be read.
  static func names() async -> [String] {
    await Task.detached {
      let process = Process()
      let output = Pipe()
      process.executableURL = URL(fileURLWithPath: tool)
      process.arguments = ["list"]
      process.standardOutput = output
      process.standardError = FileHandle.nullDevice
      guard (try? process.run()) != nil else { return [] }
      let data = output.fileHandleForReading.readDataToEndOfFile()
      process.waitUntilExit()
      return process.terminationStatus == 0 ? parse(String(decoding: data, as: UTF8.self)) : []
    }.value
  }

  static func parse(_ list: String) -> [String] {
    list.split(whereSeparator: \.isNewline).map(String.init)
      .sorted { $0.localizedStandardCompare($1) == .orderedAscending }
  }
}

/// A command to type, or to fill in from a shortcut.
struct CommandField: View {
  let title: LocalizedStringKey
  @Binding var text: String
  let shortcuts: [String]

  var body: some View {
    HStack(spacing: 6) {
      TextField(title, text: $text, prompt: Text(verbatim: "/path/to/command"))
      if !shortcuts.isEmpty {
        Menu {
          Section("Run Shortcut") {
            ForEach(shortcuts, id: \.self) { name in
              Button { text = ShortcutCommand.command(for: name) } label: { Text(verbatim: name) }
            }
          }
        } label: {
          Image(systemName: "square.2.layers.3d")
        }
        .menuStyle(.borderlessButton)
        .menuIndicator(.hidden)
        .fixedSize()
        .help("Run Shortcut")
        .accessibilityLabel(Text("Run Shortcut"))
      }
    }
  }
}

/// How the service runs commands, under the fields that edit them.
struct CommandHint: View {
  var body: some View {
    Text("Commands don't run in a shell. For pipes or variables, run a script: /bin/sh /path/to/script.sh")
      .font(.caption)
      .foregroundStyle(.secondary)
  }
}

/// Edit the commands that run when one device starts and stops streaming.
struct DeviceCommandsSheet: View {
  let model: AppModel
  let client: PairedClient
  @Environment(\.dismiss) private var dismiss
  @State private var connect: [Draft]
  @State private var disconnect: [Draft]
  @State private var shortcuts: [String]
  @State private var saving = false

  private struct Draft: Identifiable {
    let id = UUID()
    var text = ""
  }

  init(model: AppModel, client: PairedClient, initialShortcuts: [String] = []) {
    self.model = model
    self.client = client
    _shortcuts = State(initialValue: initialShortcuts)
    _connect = State(initialValue: Self.drafts(client.doCmds))
    _disconnect = State(initialValue: Self.drafts(client.undoCmds))
  }

  private static func drafts(_ commands: [ClientCommandEntry]) -> [Draft] {
    commands.isEmpty ? [Draft()] : commands.map { Draft(text: $0.cmd) }
  }

  private static func commands(_ drafts: [Draft]) -> [String] {
    drafts.map { $0.text.trimmingCharacters(in: .whitespacesAndNewlines) }.filter { !$0.isEmpty }
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 14) {
      VStack(alignment: .leading, spacing: 4) {
        Text("Commands for \(client.name)")
          .font(.headline)
        Text("Run each time this device starts or stops streaming, pausing and resuming included. The stream doesn't wait for them.")
          .font(.caption)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
      }

      let skipping = model.appsSkippingDeviceCommands.map(\.name).formatted(.list(type: .and).locale(AppLanguage.locale))
      if !skipping.isEmpty {
        HStack(spacing: 10) {
          Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.orange)
          Text("These apps skip device commands: \(skipping)")
            .font(.callout)
            .fixedSize(horizontal: false, vertical: true)
          Spacer(minLength: 8)
          Button("Allow in All Apps") { allowInAllApps() }
            .controlSize(.small)
            .disabled(saving || model.phase != .running)
        }
        .padding(10)
        .background(Color.orange.opacity(0.11), in: .rect(cornerRadius: 10))
      }

      Form {
        rows(title: "When Streaming Starts", $connect)
        rows(title: "When Streaming Ends", $disconnect)
        Section {} footer: { CommandHint() }
      }
      .formStyle(.grouped)
      .frame(height: 310)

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
    .task { shortcuts = await ShortcutCommand.names() }
  }

  private func rows(title: LocalizedStringKey, _ drafts: Binding<[Draft]>) -> some View {
    Section {
      ForEach(drafts) { $draft in
        HStack {
          CommandField(title: "Command", text: $draft.text, shortcuts: shortcuts)
          Button(role: .destructive) {
            drafts.wrappedValue.removeAll { $0.id == draft.id }
          } label: {
            Image(systemName: "minus.circle").foregroundStyle(.secondary)
          }
          .buttonStyle(.borderless)
          .help("Remove")
        }
      }
      Button {
        drafts.wrappedValue.append(Draft())
      } label: {
        Label("Add Command", systemImage: "plus")
      }
      .controlSize(.small)
    } header: {
      Text(title)
    }
  }

  private func allowInAllApps() {
    saving = true
    Task {
      await model.allowDeviceCommandsInAllApps()
      saving = false
    }
  }

  private func save() {
    saving = true
    Task {
      // The device may have changed since the sheet opened.
      let current = model.clients.first { $0.uuid == client.uuid } ?? client
      let ok = await model.setClientCommands(current, connect: Self.commands(connect), disconnect: Self.commands(disconnect))
      saving = false
      if ok { dismiss() }
    }
  }
}
