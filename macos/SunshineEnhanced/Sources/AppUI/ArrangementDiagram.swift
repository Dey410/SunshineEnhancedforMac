import HostKit
import SwiftUI

/// Screen-arrangement illustration modeled after System Settings › Displays.
/// Shows the physical display alongside the iPad virtual display in Extend (left/right/above/below)
/// or Replace mode.
public struct ArrangementDiagram: View {
  public enum Mode: Equatable, Sendable {
    case extend
    case replace
  }

  public enum Size: Sendable {
    /// In its own tinted box, beside text.
    case compact
    case regular
    /// On Home's stage, where the displays stand on one line.
    case large
  }

  let mode: Mode
  var size: Size = .regular
  var edge: DisplayEdge = .right
  var physicalLabel: String? = nil
  var clientLabel: String = "iPad"
  var standby: Bool = false
  var onMove: ((DisplayEdge) -> Void)?
  @GestureState private var dragOffset: CGSize = .zero

  public init(mode: Mode, size: Size = .regular, edge: DisplayEdge = .right,
              physicalLabel: String? = nil, clientLabel: String = "iPad", standby: Bool = false,
              onMove: ((DisplayEdge) -> Void)? = nil) {
    self.onMove = onMove
    self.mode = mode
    self.size = size
    self.edge = edge
    self.physicalLabel = physicalLabel
    self.clientLabel = clientLabel
    self.standby = standby
  }

  private var isVertical: Bool {
    mode == .extend && (edge == .above || edge == .below)
  }

  private var compact: Bool { size == .compact }

  private var macSize: CGSize {
    switch size {
    case .compact: isVertical ? CGSize(width: 98, height: 60) : CGSize(width: 112, height: 70)
    case .regular: isVertical ? CGSize(width: 132, height: 80) : CGSize(width: 152, height: 94)
    case .large: isVertical ? CGSize(width: 122, height: 74) : CGSize(width: 204, height: 124)
    }
  }

  private var ipadSize: CGSize {
    switch size {
    case .compact: isVertical ? CGSize(width: 72, height: 50) : CGSize(width: 78, height: 56)
    case .regular: isVertical ? CGSize(width: 96, height: 64) : CGSize(width: 106, height: 76)
    case .large: isVertical ? CGSize(width: 82, height: 60) : CGSize(width: 132, height: 96)
    }
  }

  /// On the stage a long name ends at its display's edge rather than pushing the other one away.
  private func labelWidth(_ display: CGSize) -> CGFloat? {
    size == .large && !isVertical ? display.width : nil
  }

  public var body: some View {
    let spacing: CGFloat = compact ? 8 : 12
    Group {
      if isVertical {
        VStack(alignment: .center, spacing: spacing) {
          if edge == .above {
            ipadDisplay
            physicalDisplay
          } else {
            physicalDisplay
            ipadDisplay
          }
        }
      } else {
        HStack(alignment: size == .large ? .bottom : .center, spacing: spacing) {
          if mode == .extend && edge == .left {
            ipadDisplay
            physicalDisplay
          } else {
            physicalDisplay
            ipadDisplay
          }
        }
      }
    }
    .padding(.vertical, size == .large ? 0 : compact ? 14 : 18)
    .padding(.horizontal, compact ? 12 : 18)
    .frame(maxWidth: .infinity)
    .background(.quaternary.opacity(compact ? 0.38 : 0), in: .rect(cornerRadius: 10))
    .animation(.spring(duration: 0.25, bounce: 0.15), value: edge)
    .accessibilityElement(children: .ignore)
    .accessibilityLabel(mode == .replace
      ? Text("Display off, iPad is the primary display")
      : Text("Display stays on, iPad is an extended display beside it"))
  }

  private var physicalDisplay: some View {
    VStack(spacing: 5) {
      if mode == .replace {
        ZStack {
          RoundedRectangle(cornerRadius: 7)
            .fill(.quaternary.opacity(0.35))
          RoundedRectangle(cornerRadius: 7)
            .strokeBorder(style: StrokeStyle(lineWidth: 1.4, dash: [4, 3]))
            .foregroundStyle(.secondary.opacity(0.7))
          VStack(spacing: 3) {
            Image(systemName: "power")
              .font(.system(size: compact ? 11 : 13, weight: .medium))
              .foregroundStyle(.secondary)
            Text("Off")
              .font(.caption2)
              .foregroundStyle(.secondary)
          }
        }
        .frame(width: macSize.width, height: macSize.height)
      } else {
        displayBezel(size: macSize, isPrimary: true, isSelected: false,
                     colors: [Color.blue.opacity(0.75), Color.indigo.opacity(0.85), Color.purple.opacity(0.7)])
      }
      if let physicalLabel, !physicalLabel.isEmpty {
        Text(verbatim: physicalLabel)
          .font(.caption2)
          .foregroundStyle(.secondary)
          .lineLimit(1)
          .frame(maxWidth: labelWidth(macSize))
      } else {
        Text("Display")
          .font(.caption2)
          .foregroundStyle(.secondary)
      }
    }
  }

  @ViewBuilder private var ipadDisplay: some View {
    if let onMove, mode == .extend {
      tablet.offset(dragOffset)
        .zIndex(1)
        .gesture(DragGesture(minimumDistance: 8, coordinateSpace: .global)
          .updating($dragOffset) { drag, offset, _ in offset = drag.translation }
          .onEnded { drag in
            let delta = drag.translation
            let h = (macSize.width + ipadSize.width) / 2 + 12
            let v = (macSize.height + ipadSize.height) / 2 + 32
            let x = delta.width + (edge == .left ? -h : edge == .right ? h : 0)
            let y = delta.height + (edge == .above ? -v : edge == .below ? v : 0)
            guard max(abs(x), abs(y)) > 24 else { return }
            onMove(abs(x) > abs(y) ? (x < 0 ? .left : .right) : (y < 0 ? .above : .below))
          })
    } else {
      tablet
    }
  }

  private var tablet: some View {
    VStack(spacing: 5) {
      displayBezel(
        size: ipadSize,
        isPrimary: mode == .replace,
        isSelected: !standby,
        colors: standby
          ? [Color.cyan.opacity(0.32), Color.blue.opacity(0.36), Color.indigo.opacity(0.32)]
          : [Color.cyan.opacity(0.8), Color.blue.opacity(0.9), Color.indigo.opacity(0.85)]
      )
      .opacity(standby ? 0.78 : 1)
      Text(verbatim: clientLabel.isEmpty ? "iPad" : clientLabel)
        .font(.caption2.weight(standby ? .regular : .semibold))
        .foregroundStyle(standby ? Color.secondary : Color.accentColor)
        .lineLimit(1)
        .frame(maxWidth: labelWidth(ipadSize))
    }
  }

  private func displayBezel(size: CGSize, isPrimary: Bool, isSelected: Bool, colors: [Color]) -> some View {
    ZStack {
      RoundedRectangle(cornerRadius: 7)
        .fill(Color.black.opacity(0.86))
      RoundedRectangle(cornerRadius: 5)
        .fill(LinearGradient(colors: colors, startPoint: .topLeading, endPoint: .bottomTrailing))
        .overlay(alignment: .top) {
          if isPrimary {
            Rectangle()
              .fill(Color.white.opacity(0.82))
              .frame(height: compact ? 5 : 6)
          }
        }
        .overlay(alignment: .topLeading) {
          RoundedRectangle(cornerRadius: 2.5)
            .fill(Color.white.opacity(0.26))
            .overlay(RoundedRectangle(cornerRadius: 2.5).strokeBorder(Color.white.opacity(0.35), lineWidth: 0.5))
            .frame(width: size.width * 0.48, height: size.height * 0.44)
            .padding(.top, isPrimary ? (compact ? 11 : 14) : (compact ? 8 : 10))
            .padding(.leading, compact ? 7 : 9)
        }
        .overlay(alignment: .bottom) {
          if isPrimary {
            Capsule()
              .fill(Color.white.opacity(0.65))
              .frame(width: size.width * 0.42, height: 3.5)
              .padding(.bottom, 4)
          }
        }
        .clipShape(.rect(cornerRadius: 5))
        .padding(2.5)
    }
    .frame(width: size.width, height: size.height)
    .overlay(
      RoundedRectangle(cornerRadius: 7)
        .strokeBorder(isSelected ? Color.accentColor : Color.clear, lineWidth: 2)
    )
    .shadow(color: isSelected ? Color.accentColor.opacity(0.24) : Color.black.opacity(0.14), radius: isSelected ? 6 : 4, y: 2)
  }
}
