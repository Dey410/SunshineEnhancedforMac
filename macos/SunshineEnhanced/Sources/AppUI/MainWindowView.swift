import SwiftUI

/// A page of the main window, picked in the toolbar.
public enum Page: String, CaseIterable, Identifiable, Sendable {
  case home, displays, apps, devices, logs

  public var id: String { rawValue }

  /// The page's name in the toolbar, as its key in the string catalog.
  public var titleKey: String {
    switch self {
    case .home: "Home"
    case .displays: "Displays"
    case .apps: "Apps"
    case .devices: "Devices"
    case .logs: "Tools"
    }
  }

  /// The page's name in the toolbar.
  public var title: LocalizedStringKey {
    LocalizedStringKey(titleKey)
  }

  /// The page's icon.
  public var symbol: String {
    switch self {
    case .home: "house"
    case .displays: "display.2"
    case .apps: "square.grid.2x2"
    case .devices: "ipad.landscape"
    case .logs: "wrench.and.screwdriver"
    }
  }
}

/// The main window: pages picked in the middle of the toolbar, the service's state and the
/// Settings button on its right.
public struct MainWindowView: View {
  let model: AppModel
  let loginItem: LoginItem?
  @Environment(\.openSettings) private var openSettings

  /// - Parameters:
  ///   - model: The app's model.
  ///   - loginItem: Open at Login, for Home to warn when launchd refuses it.
  public init(model: AppModel, loginItem: LoginItem? = nil) {
    self.model = model
    self.loginItem = loginItem
  }

  public var body: some View {
    let pageBinding = Binding<Page>(
      get: { model.selectedPage },
      set: { model.selectedPage = $0 }
    )
    let pairingBinding = Binding<Bool>(
      get: { model.pairingSheetPresented },
      set: { model.pairingSheetPresented = $0 }
    )
    let commandPaletteBinding = Binding<Bool>(
      get: { model.commandPalettePresented },
      set: { model.commandPalettePresented = $0 }
    )
    let onboardingBinding = Binding<Bool>(
      get: { model.onboardingPresented },
      set: { model.onboardingPresented = $0 }
    )

    Group {
      switch model.selectedPage {
      case .home:
        HomeView(model: model, loginItem: loginItem)
      case .displays:
        DisplaysView(model: model)
      case .apps:
        AppsView(model: model)
      case .devices:
        DevicesView(model: model)
      case .logs:
        DiagnosticsView(model: model)
      }
    }
    .frame(minWidth: 820, minHeight: 560)
    .background(Color(nsColor: .windowBackgroundColor))
    .toolbar {
      ToolbarItem(placement: .principal) {
        Picker("Page", selection: pageBinding) {
          ForEach(Page.allCases) { page in
            Label(page.title, systemImage: page.symbol)
              .tag(page)
          }
        }
        .pickerStyle(.segmented)
        .labelsHidden()
      }
      ToolbarItemGroup(placement: .primaryAction) {
        if model.selectedPage != .home {
          StatusDot(tone: model.summary.tone, size: 8)
            .padding(.horizontal, 6)
            .accessibilityLabel(Text(verbatim: model.summary.title))
            .help(model.summary.title)
        }
        Button {
          model.commandPalettePresented = true
        } label: {
          Label("Quick Search", systemImage: "magnifyingglass")
        }
        .keyboardShortcut("k", modifiers: .command)
        .help("Quick Search (⌘K)")
        SettingsLink {
          Label("Settings", systemImage: "gearshape")
        }
        .help("Settings")
      }
    }
    .toolbar(removing: .title)
    .sheet(isPresented: pairingBinding) {
      PairingSheet(model: model)
    }
    .sheet(isPresented: commandPaletteBinding) {
      CommandPaletteSheet(model: model) {
        openSettings()
      }
    }
    .sheet(isPresented: onboardingBinding) {
      OnboardingSheet(model: model)
    }
    .modifier(NoticeAlert(model: model))
    .onAppear {
      model.surfaceAppeared()
      model.maybeAutoPresentOnboarding()
    }
    .onChange(of: model.config != nil) { _, loaded in
      if loaded {
        model.maybeAutoPresentOnboarding()
      }
    }
    .onDisappear { model.surfaceDisappeared() }
  }
}
