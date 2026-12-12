import AppKit
import HostKit
import SwiftUI

/// Spotlight-style `⌘K` command palette to jump to any page, setting tab, paired device, or quick action.
public struct CommandPaletteSheet: View {
  let model: AppModel
  let openSettings: () -> Void
  @Environment(\.dismiss) private var dismiss

  @State private var query = ""
  @State private var selectedIndex = 0
  @FocusState private var searchFocused: Bool

  public init(model: AppModel, openSettings: @escaping () -> Void) {
    self.model = model
    self.openSettings = openSettings
  }

  private enum Category: Equatable {
    case pages, actions, settings, devices

    var title: String {
      switch self {
      case .pages: String(localized: "Pages")
      case .actions: String(localized: "Actions")
      case .settings: String(localized: "Settings")
      case .devices: String(localized: "Paired Devices")
      }
    }
  }

  private struct PaletteItem: Identifiable {
    let id: String
    let category: Category
    let title: String
    let subtitle: String
    let symbol: String
    let shortcut: String?
    let keywords: String
    let presentsSheet: Bool
    let action: @MainActor () -> Void

    init(id: String, category: Category, title: String, subtitle: String, symbol: String,
         shortcut: String? = nil, keywords: String, presentsSheet: Bool = false,
         action: @escaping @MainActor () -> Void) {
      self.id = id
      self.category = category
      self.title = title
      self.subtitle = subtitle
      self.symbol = symbol
      self.shortcut = shortcut
      self.keywords = keywords
      self.presentsSheet = presentsSheet
      self.action = action
    }
  }

  private var allItems: [PaletteItem] {
    var items: [PaletteItem] = [
      // Pages
      PaletteItem(id: "page-home", category: .pages, title: String(localized: "Home"),
                  subtitle: String(localized: "Host status, active streams, and readiness"),
                  symbol: "house", shortcut: "⌘1", keywords: "home status host 主页 状态 串流 主机",
                  action: { model.selectedPage = .home }),
      PaletteItem(id: "page-displays", category: .pages, title: String(localized: "Displays"),
                  subtitle: String(localized: "Desktop Arrangement"),
                  symbol: "display.2", shortcut: "⌘2", keywords: "desktop extend replace layout display arrangement 桌面 扩展 替换 屏幕排列",
                  action: { model.selectedPage = .displays }),
      PaletteItem(id: "page-apps", category: .pages, title: String(localized: "Apps"),
                  subtitle: String(localized: "Streaming app library"),
                  symbol: "square.grid.2x2", shortcut: "⌘3", keywords: "apps library scan games 应用 游戏",
                  action: { model.selectedPage = .apps }),
      PaletteItem(id: "page-devices", category: .pages, title: String(localized: "Devices"),
                  subtitle: String(localized: "Manage paired iPads and per-device permissions"),
                  symbol: "ipad.landscape", shortcut: "⌘4", keywords: "devices clients ipad unpair 设备 客户端 配对 权限",
                  action: { model.selectedPage = .devices }),
      PaletteItem(id: "page-doctor", category: .pages, title: String(localized: "Diagnostics & Network"),
                  subtitle: String(localized: "Log diagnostics, host addresses, ports, and component checks"),
                  symbol: "stethoscope", shortcut: "⌘5", keywords: "doctor health check diagnostics network ip ipv6 ports upnp lan wan 诊断 网络 端口 检查",
                  action: { model.openDiagnostics(.doctor) }),
      PaletteItem(id: "page-toolbox", category: .pages, title: String(localized: "Test Toolbox"),
                  subtitle: String(localized: "Latency clock, touch pad, frame pacing, and mic monitor"),
                  symbol: "wrench.and.screwdriver", keywords: "toolbox latency clock pencil mic pacing sync 工具箱 延迟 触控 压感 麦克风 帧率",
                  action: { model.openDiagnostics(.toolbox) }),
      PaletteItem(id: "page-history", category: .pages, title: String(localized: "History"),
                  subtitle: String(localized: "Every past stream, by day and device"),
                  symbol: "clock.arrow.circlepath", keywords: "history sessions streams past 历史 记录 串流",
                  action: { model.openHistory() }),
      PaletteItem(id: "page-logs", category: .pages, title: String(localized: "Logs"),
                  subtitle: String(localized: "Filter live service logs and export ZIP"),
                  symbol: "doc.text.magnifyingglass", keywords: "logs export zip debug 日志 导出 调试",
                  action: { model.openDiagnostics(.logs) }),

      // Actions
      PaletteItem(id: "act-pair", category: .actions, title: String(localized: "Pair Device…"),
                  subtitle: String(localized: "Enter 4-digit PIN or create a 3-minute OTP code"),
                  symbol: "plus.circle", keywords: "pair pin otp connect 配对 验证码 连接",
                  presentsSheet: true,
                  action: { model.openPairingFlow() }),
      PaletteItem(id: "act-guide", category: .actions, title: String(localized: "Setup Guide"),
                  subtitle: String(localized: "Walk through permissions, audio drivers, and first pairing"),
                  symbol: "sparkles", keywords: "onboarding wizard setup guide 引导 向导 初始化",
                  presentsSheet: true,
                  action: { model.onboardingPresented = true }),
      PaletteItem(id: "act-updates", category: .actions, title: String(localized: "Check for Updates"),
                  subtitle: String(localized: "Open General settings and check for newer releases"),
                  symbol: "arrow.down.circle", keywords: "update version release 更新 版本 检查更新",
                  action: {
                    model.selectedSettingsTab = .general
                    openSettings()
                    Task { await model.checkForUpdates(force: true) }
                  }),
      PaletteItem(id: "act-config-dir", category: .actions, title: String(localized: "Configuration Folder"),
                  subtitle: String(localized: "Reveal sunshine.conf and apps.json in Finder"),
                  symbol: "folder", keywords: "config folder finder sunshine.conf apps.json 配置目录 访达",
                  action: {
                    let configDir = AppLanguage.serviceConfigFile(environment: ProcessInfo.processInfo.environment)
                      .deletingLastPathComponent()
                    try? FileManager.default.createDirectory(at: configDir, withIntermediateDirectories: true)
                    NSWorkspace.shared.open(configDir)
                  }),

      // Settings Tabs
      PaletteItem(id: "set-general", category: .settings, title: String(localized: "General Settings"),
                  subtitle: String(localized: "Host name, language, Open at Login, updates"),
                  symbol: "gearshape", shortcut: "⌘,", keywords: "settings general name language login menubar 设置 通用 语言 开机启动 菜单栏",
                  action: { model.selectedSettingsTab = .general; openSettings() }),
      PaletteItem(id: "set-display", category: .settings, title: String(localized: "Display & Input Settings"),
                  subtitle: String(localized: "UI scale, HEVC/HDR, bitrate, VideoToolbox, touch"),
                  symbol: "display", keywords: "settings display scale hevc av1 hdr bitrate touch pencil scroll videotoolbox 设置 显示 缩放 编码 码率 触控",
                  action: { model.selectedSettingsTab = .display; openSettings() }),
      PaletteItem(id: "set-audio", category: .settings, title: String(localized: "Audio Settings"),
                  subtitle: String(localized: "Audio format, high-quality Dolby, virtual audio drivers"),
                  symbol: "speaker.wave.2", keywords: "settings audio opus dolby ac3 eac3 speaker microphone driver 设置 音频 杜比 扬声器 麦克风 驱动",
                  action: { model.selectedSettingsTab = .audio; openSettings() }),
      PaletteItem(id: "set-network", category: .settings, title: String(localized: "Network Settings"),
                  subtitle: String(localized: "USB wired, IPv6, discovery, UPnP, port, FEC, encryption"),
                  symbol: "wifi", keywords: "settings network usb ipv6 discovery bonjour pairing port fec encryption 设置 网络 有线 发现 端口 加密",
                  action: { model.selectedSettingsTab = .network; openSettings() }),
      PaletteItem(id: "set-privacy", category: .settings, title: String(localized: "Permissions Settings"),
                  subtitle: String(localized: "macOS privacy permissions, service restart, and config folder"),
                  symbol: "hand.raised", keywords: "settings privacy permissions restart config folder 设置 隐私 权限 录屏 辅助功能 配置目录",
                  action: { model.selectedSettingsTab = .privacy; openSettings() }),
    ]

    if model.canControlService {
      let insertIndex = items.firstIndex(where: { $0.category == .settings }) ?? items.count
      if model.phase == .running {
        items.insert(PaletteItem(
          id: "act-restart",
          category: .actions,
          title: String(localized: "Restart Service"),
          subtitle: String(localized: "Restart the background streaming service"),
          symbol: "arrow.clockwise",
          keywords: "restart service 重启 服务",
          action: { model.requestServiceRestart() }
        ), at: insertIndex)
      } else if !model.phase.isBusy {
        items.insert(PaletteItem(
          id: "act-start",
          category: .actions,
          title: String(localized: "Start Service"),
          subtitle: String(localized: "Start the background streaming service"),
          symbol: "play.fill",
          keywords: "start service 启动 服务",
          action: { model.startService() }
        ), at: insertIndex)
      }
    }

    for client in model.clients {
      let label = client.name.isEmpty ? client.uuid : client.name
      items.append(PaletteItem(
        id: "client-\(client.id)",
        category: .devices,
        title: label,
        subtitle: String(localized: "Paired Device"),
        symbol: Formatting.deviceSymbol(for: client.name),
        keywords: "device client \(label)",
        action: { model.showDevice(id: client.id) }
      ))
    }

    return items
  }

  private var filtered: [PaletteItem] {
    let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
    guard !trimmed.isEmpty else { return allItems }
    return allItems.filter { item in
      item.title.localizedCaseInsensitiveContains(trimmed) ||
        item.subtitle.localizedCaseInsensitiveContains(trimmed) ||
        item.keywords.localizedCaseInsensitiveContains(trimmed)
    }
  }

  public var body: some View {
    VStack(spacing: 0) {
      HStack(spacing: 10) {
        Image(systemName: "magnifyingglass")
          .font(.body)
          .foregroundStyle(.secondary)
        TextField(String(localized: "Search pages, settings, devices, or actions…"), text: $query)
          .textFieldStyle(.plain)
          .font(.body)
          .focused($searchFocused)
          .onSubmit { runSelected() }
        if !query.isEmpty {
          Button {
            query = ""
          } label: {
            Image(systemName: "xmark.circle.fill")
              .foregroundStyle(.tertiary)
          }
          .buttonStyle(.plain)
        }
        Text(verbatim: "ESC")
          .font(.caption2.weight(.medium))
          .foregroundStyle(.tertiary)
          .padding(.horizontal, 5)
          .padding(.vertical, 2)
          .background(.quaternary.opacity(0.6), in: .rect(cornerRadius: 4))
      }
      .padding(.horizontal, 16)
      .padding(.vertical, 12)

      Divider()

      if filtered.isEmpty {
        Text("No matching commands")
          .font(.callout)
          .foregroundStyle(.secondary)
          .frame(maxWidth: .infinity, minHeight: 160)
      } else {
        ScrollViewReader { proxy in
          ScrollView {
            VStack(alignment: .leading, spacing: 2) {
              ForEach(Array(filtered.enumerated()), id: \.element.id) { index, item in
                let isSelected = index == min(selectedIndex, filtered.count - 1)
                let showHeader = index == 0 || filtered[index - 1].category != item.category
                if showHeader {
                  Text(verbatim: item.category.title)
                    .font(.caption2.weight(.semibold))
                    .foregroundStyle(.tertiary)
                    .padding(.horizontal, 12)
                    .padding(.top, index == 0 ? 4 : 10)
                    .padding(.bottom, 2)
                }
                Button {
                  execute(item)
                } label: {
                  HStack(spacing: 10) {
                    Image(systemName: item.symbol)
                      .font(.system(size: 13, weight: .medium))
                      .foregroundStyle(isSelected ? Color.white : Color.secondary)
                      .frame(width: 24, height: 24)
                    VStack(alignment: .leading, spacing: 1) {
                      Text(verbatim: item.title)
                        .font(.callout.weight(.medium))
                        .foregroundStyle(isSelected ? Color.white : Color.primary)
                      Text(verbatim: item.subtitle)
                        .font(.caption)
                        .foregroundStyle(isSelected ? AnyShapeStyle(Color.white.opacity(0.82)) : AnyShapeStyle(.secondary))
                        .lineLimit(1)
                    }
                    Spacer()
                    if let shortcut = item.shortcut {
                      Text(verbatim: shortcut)
                        .font(.caption)
                        .foregroundStyle(isSelected ? AnyShapeStyle(Color.white.opacity(0.82)) : AnyShapeStyle(.tertiary))
                    }
                  }
                  .padding(.horizontal, 12)
                  .padding(.vertical, 7)
                  .background(isSelected ? Color.accentColor : Color.clear, in: .rect(cornerRadius: 8))
                  .contentShape(.rect)
                }
                .buttonStyle(.plain)
                .id(item.id)
              }
            }
            .padding(8)
          }
          .frame(height: 340)
          .onChange(of: selectedIndex) { _, idx in
            guard !filtered.isEmpty else { return }
            let clamped = max(0, min(idx, filtered.count - 1))
            withAnimation(.easeOut(duration: 0.12)) {
              proxy.scrollTo(filtered[clamped].id, anchor: nil)
            }
          }
        }
      }
    }
    .frame(width: 520)
    .onAppear {
      searchFocused = true
      selectedIndex = 0
    }
    .onChange(of: query) { _, _ in
      selectedIndex = 0
    }
    .onKeyPress(.upArrow) {
      if !filtered.isEmpty {
        selectedIndex = max(0, selectedIndex - 1)
      }
      return .handled
    }
    .onKeyPress(.downArrow) {
      if !filtered.isEmpty {
        selectedIndex = min(filtered.count - 1, selectedIndex + 1)
      }
      return .handled
    }
    .onKeyPress(.escape) {
      dismiss()
      return .handled
    }
  }

  private func runSelected() {
    guard !filtered.isEmpty else { return }
    let idx = min(selectedIndex, filtered.count - 1)
    execute(filtered[idx])
  }

  private func execute(_ item: PaletteItem) {
    dismiss()
    if item.presentsSheet {
      // Wait for CommandPaletteSheet to finish dismissing before presenting another sheet on MainWindowView.
      Task { @MainActor in
        try? await Task.sleep(for: .milliseconds(220))
        item.action()
      }
    } else {
      item.action()
    }
  }
}
