import HostKit
import SwiftUI

/// The ended streams read so far, page by page, newest first.
struct HistoryPages {
  /// How many records to ask for at once.
  static let size = 100

  private(set) var sessions: [SessionSummary] = []
  /// Whether the service may have older records.
  private(set) var hasMore = false
  /// How many of the service's records have been read.
  private(set) var offset = 0

  init() {}

  /// Start over with the first page.
  init(firstPage: [SessionSummary]) {
    append(firstPage)
  }

  /// Add the next page. A stream that ended since the last one shifts the rest, so records
  /// already shown can come again.
  mutating func append(_ page: [SessionSummary]) {
    let known = Set(sessions.map(\.uuid))
    sessions += page.filter { $0.endTime != nil && !known.contains($0.uuid) }
    offset += page.count
    hasMore = page.count == Self.size
  }

  /// Whether every stream that started on or after a date has been read. The records come by the
  /// time they ended, so one that ended before the date means the rest started before it too.
  func covers(_ date: Date) -> Bool {
    !hasMore || sessions.last?.endTime.map { $0 < date } ?? false
  }

  /// Drop a record the service deleted.
  mutating func remove(uuid: String) {
    remove { $0.uuid == uuid }
  }

  /// Drop the records the service deletes when it keeps only a number of days.
  mutating func remove(olderThan days: Int, now: Date = Date()) {
    let cutoff = now.addingTimeInterval(-Double(days) * 86_400)
    remove { ($0.endTime ?? now) < cutoff }
  }

  private mutating func remove(where gone: (SessionSummary) -> Bool) {
    let before = sessions.count
    sessions.removeAll(where: gone)
    offset -= before - sessions.count
  }

  /// The records by the day they started on, newest first.
  func days(calendar: Calendar = .current) -> [(day: Date, sessions: [SessionSummary])] {
    Dictionary(grouping: sessions) { calendar.startOfDay(for: $0.startTime) }
      .sorted { $0.key > $1.key }
      .map { ($0.key, $0.value) }
  }
}

/// Every ended stream the service remembers, by day, beside an overview or the chosen stream.
struct SessionHistoryView: View {
  let model: AppModel
  @State private var pages: HistoryPages
  @State private var phase: Phase
  @State private var selection = Item.overview
  /// The chosen stream. It stays open when the list starts over without it.
  @State private var opened: SessionSummary?
  /// The stream to bring to the top of the list.
  @State private var scrollTarget: String?
  /// A shorter time to keep streams, waiting for the user to confirm what it deletes.
  @State private var pendingDays: Int?

  private enum Phase { case loading, loaded, failed }

  private enum Item: Hashable {
    case overview
    case stream(String)
  }

  /// What the list depends on: it starts over when any of this changes.
  private struct Key: Hashable {
    var device: String?
    var latest: String?
    var running: Bool
  }

  private static let dayChoices = [30, 90, 365]

  init(model: AppModel, initialPages: HistoryPages? = nil, initialSession: SessionSummary? = nil) {
    self.model = model
    _pages = State(initialValue: initialPages ?? HistoryPages())
    _phase = State(initialValue: initialPages == nil ? .loading : .loaded)
    _opened = State(initialValue: initialSession)
    _selection = State(initialValue: initialSession.map { .stream($0.uuid) } ?? .overview)
  }

  private var key: Key {
    Key(device: model.historyDeviceID, latest: model.recent.first?.uuid, running: model.phase == .running)
  }

  private var historyDays: Int { model.config?.historyDays ?? 0 }
  private var isEmpty: Bool { pages.sessions.isEmpty && !pages.hasMore }

  var body: some View {
    HStack(spacing: 0) {
      sidebar
        .frame(width: 316)
        .background(Color(nsColor: .underPageBackgroundColor).opacity(0.65))
      Divider()
      detail.frame(maxWidth: .infinity, maxHeight: .infinity)
    }
    .task(id: key) { await reload() }
    .onChange(of: model.historyDeviceID) { show(nil) }
    .alert(
      pendingDays.map { String(localized: "Delete streams older than \($0) days?") } ?? "",
      isPresented: Binding(get: { pendingDays != nil }, set: { if !$0 { pendingDays = nil } }),
      presenting: pendingDays
    ) { days in
      Button("Cancel", role: .cancel) {}
      Button("Delete Older Streams", role: .destructive) { keep(days) }
    } message: { _ in
      Text("The service deletes them now, and keeps deleting streams as they reach that age. This can't be undone.")
    }
  }

  // MARK: List

  private var sidebar: some View {
    VStack(spacing: 0) {
      Picker("Device", selection: Binding(get: { model.historyDeviceID }, set: { model.historyDeviceID = $0 })) {
        Text("All Devices").tag(String?.none)
        Divider()
        ForEach(model.clients) { client in
          Text(verbatim: client.name).tag(Optional(client.uuid))
        }
      }
      .labelsHidden()
      .fixedSize()
      .frame(maxWidth: .infinity, alignment: .leading)
      .padding(.horizontal, 12)
      .padding(.vertical, 9)

      Divider()

      if phase == .loaded, !isEmpty {
        list
      } else {
        Spacer(minLength: 0)
      }

      Divider()

      HStack {
        Text("Keep History").foregroundStyle(.secondary)
        Spacer()
        Picker("Keep History", selection: Binding(get: { historyDays }, set: { choose($0) })) {
          Text("Forever").tag(0)
          ForEach(Self.dayChoices, id: \.self) { days in
            Text("\(days) days").tag(days)
          }
          if historyDays > 0, !Self.dayChoices.contains(historyDays) {
            Text("\(historyDays) days").tag(historyDays)
          }
        }
        .labelsHidden()
        .fixedSize()
        .disabled(model.phase != .running || model.config == nil)
      }
      .font(.callout)
      .controlSize(.small)
      .padding(.horizontal, 12)
      .padding(.vertical, 9)
    }
  }

  private var list: some View {
    ScrollViewReader { proxy in
      List(selection: Binding<Item?>(get: { selection }, set: { choose($0) })) {
        Label("Overview", systemImage: "chart.bar.xaxis").tag(Item.overview)
        ForEach(pages.days(), id: \.day) { day, sessions in
          Section {
            ForEach(sessions) { session in
              StreamRow(session: session, slot: DevicePalette.slot(of: session, among: model.clients))
                .tag(Item.stream(session.uuid))
            }
          } header: {
            HStack(spacing: 4) {
              Text(verbatim: Formatting.day(day))
              Spacer(minLength: 8)
              // The oldest day shown may go on in the next page.
              if pages.covers(day) {
                Text("\(sessions.count) streams")
                Text(verbatim: "· \(Formatting.duration(sessions.reduce(0) { $0 + $1.durationSeconds }))")
              }
            }
            .lineLimit(1)
            .monospacedDigit()
            .padding(.trailing, 14)
          }
        }
        if pages.hasMore {
          ProgressView()
            .controlSize(.small)
            .frame(maxWidth: .infinity)
            .padding(.vertical, 8)
            // Another page may not fill the window, so look again after each.
            .task(id: pages.offset) { await loadMore() }
        }
      }
      .listStyle(.sidebar)
      .scrollContentBackground(.hidden)
      .onChange(of: scrollTarget) {
        guard let scrollTarget else { return }
        withAnimation { proxy.scrollTo(scrollTarget, anchor: .top) }
        self.scrollTarget = nil
      }
    }
  }

  // MARK: Detail

  @ViewBuilder private var detail: some View {
    switch phase {
    case .loading:
      ProgressView().controlSize(.small)
    case .failed:
      ContentUnavailableView {
        Label("History unavailable", systemImage: "clock.arrow.circlepath")
      } description: {
        Text("Check that the service is running.")
      } actions: {
        Button("Try Again") {
          phase = .loading
          Task { await reload() }
        }
        .disabled(model.phase != .running)
      }
    case .loaded where isEmpty:
      ContentUnavailableView {
        Label("No streams yet", systemImage: "clock.arrow.circlepath")
      } description: {
        Text("Completed streams will appear here with frame rate and network diagnostics.")
      }
    case .loaded:
      if let opened {
        StreamDetailPane(model: model, session: opened) { removed(opened) }
          .id(opened.uuid)
      } else {
        StreamOverviewPane(
          overview: StreamOverview(sessions: pages.sessions, clients: model.clients),
          device: model.historyDeviceID.flatMap { id in model.clients.first { $0.uuid == id }?.name },
          onSelectDay: { day in scrollTarget = pages.days().first { $0.day == day }?.sessions.first?.uuid },
          onSelectStream: { session in
            show(session)
            scrollTarget = session.uuid
          }
        )
      }
    }
  }

  /// Open a stream beside the list, or the overview.
  private func show(_ session: SessionSummary?) {
    opened = session
    selection = session.map { .stream($0.uuid) } ?? .overview
  }

  private func choose(_ item: Item?) {
    switch item {
    case .overview: show(nil)
    case .stream(let uuid): show(pages.sessions.first { $0.uuid == uuid })
    // A click beside the rows keeps what is open.
    case nil: break
    }
  }

  /// Take a deleted stream out of the list and open the one that moves into its place.
  private func removed(_ session: SessionSummary) {
    let index = pages.sessions.firstIndex { $0.uuid == session.uuid }
    pages.remove(uuid: session.uuid)
    guard opened?.uuid == session.uuid else { return }
    show(index.flatMap { pages.sessions.isEmpty ? nil : pages.sessions[min($0, pages.sessions.count - 1)] })
  }

  // MARK: Loading

  /// Read the first page, and more until the overview's days are complete.
  private func reload() async {
    let device = model.historyDeviceID
    let start = StreamOverview.start()
    var fresh = HistoryPages()
    repeat {
      let page = await model.sessionHistory(offset: fresh.offset, limit: HistoryPages.size, device: device)
      guard !Task.isCancelled else { return }
      guard let page else {
        pages = HistoryPages()
        phase = model.phase == .starting ? .loading : .failed
        return
      }
      fresh.append(page)
    } while !fresh.covers(start)
    pages = fresh
    phase = .loaded
  }

  private func loadMore() async {
    let asked = key
    let offset = pages.offset
    let page = await model.sessionHistory(offset: offset, limit: HistoryPages.size, device: model.historyDeviceID)
    // The list may have started over while the service answered.
    guard !Task.isCancelled, asked == key, offset == pages.offset else { return }
    // An empty page ends the list, so a failure doesn't ask again and again.
    pages.append(page ?? [])
  }

  private func choose(_ days: Int) {
    let shorter = days > 0 && (historyDays == 0 || days < historyDays)
    if shorter {
      pendingDays = days
    } else if days != historyDays {
      keep(days)
    }
  }

  private func keep(_ days: Int) {
    Task {
      if await model.setHistoryDays(days), days > 0 {
        pages.remove(olderThan: days)
        if let opened, !pages.sessions.contains(where: { $0.uuid == opened.uuid }) { show(nil) }
      }
    }
  }
}

/// One ended stream in the list: what differs between streams, with the device's colour from the
/// overview.
private struct StreamRow: View {
  let session: SessionSummary
  let slot: Int?
  @Environment(\.backgroundProminence) private var prominence

  private var isProminent: Bool { prominence == .increased }

  private var details: String {
    [
      session.endTime.map { Formatting.timeRange(session.startTime, $0) } ?? Formatting.time(session.startTime),
      Formatting.connectionPath(session.connectionPath),
      Formatting.shown(app: session.appName, layout: session.layout),
    ]
    .compactMap { $0 }
    .joined(separator: " · ")
  }

  /// Everything the row shows, with words for its colours.
  private var summary: String {
    let verdict: String? = switch session.verdict {
    case "degraded": String(localized: "Degraded")
    case "failed": String(localized: "Heavy Packet Loss")
    default: nil
    }
    return [name, details, Formatting.duration(session.durationSeconds), verdict].compactMap { $0 }.joined(separator: "\n")
  }

  private var name: String { session.clientName.isEmpty ? session.appName : session.clientName }

  var body: some View {
    HStack(spacing: 9) {
      Image(systemName: Formatting.connectionSymbol(session.connectionPath))
        .font(.system(size: 12, weight: .medium))
        .foregroundStyle(isProminent ? Color.white : DevicePalette.color(slot))
        .frame(width: 26, height: 26)
        .background(isProminent ? Color.white.opacity(0.2) : DevicePalette.color(slot).opacity(0.15), in: .rect(cornerRadius: 7))
        .accessibilityHidden(true)
      VStack(alignment: .leading, spacing: 1) {
        HStack(spacing: 5) {
          Text(verbatim: name)
            .fontWeight(.medium)
            .lineLimit(1)
          if session.verdict == "degraded" || session.verdict == "failed" {
            Circle()
              .fill(isProminent ? Color.white : VerdictLabel.color(session.verdict))
              .frame(width: 6, height: 6)
              .accessibilityHidden(true)
          }
          Spacer(minLength: 6)
          Text(verbatim: Formatting.duration(session.durationSeconds))
            .foregroundStyle(.secondary)
            .monospacedDigit()
            .fixedSize()
        }
        .font(.callout)
        Text(verbatim: details)
          .font(.caption)
          .foregroundStyle(.secondary)
          .monospacedDigit()
          .lineLimit(1)
      }
    }
    .padding(.vertical, 3)
    .help(summary)
    .accessibilityElement(children: .ignore)
    .accessibilityLabel(Text(verbatim: summary))
  }
}
