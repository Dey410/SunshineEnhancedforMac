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

  let mode: Mode
  var compact: Bool = false
  var edge: DisplayEdge = .right
  var physicalLabel: String? = nil
  var clientLabel: String = "iPad"
  var standby: Bool = false

  public init(mode: Mode, compact: Bool = false, edge: DisplayEdge = .right,
              physicalLabel: String? = nil, clientLabel: String = "iPad", standby: Bool = false) {
    self.mode = mode
    self.compact = compact
    self.edge = edge
    self.physicalLabel = physicalLabel
    self.clientLabel = clientLabel
    self.standby = standby
  }

  private var isVertical: Bool {
    mode == .extend && (edge == .above || edge == .below)
  }

  private var macSize: CGSize {
    if isVertical {
      return compact ? CGSize(width: 98, height: 60) : CGSize(width: 132, height: 80)
    }
    return compact ? CGSize(width: 112, height: 70) : CGSize(width: 152, height: 94)
  }

  private var ipadSize: CGSize {
    if isVertical {
      return compact ? CGSize(width: 72, height: 50) : CGSize(width: 96, height: 64)
    }
    return compact ? CGSize(width: 78, height: 56) : CGSize(width: 106, height: 76)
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
        HStack(alignment: .center, spacing: spacing) {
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
    .padding(.vertical, compact ? 14 : 18)
    .padding(.horizontal, compact ? 12 : 18)
    .frame(maxWidth: .infinity)
    .background(.quaternary.opacity(0.38), in: .rect(cornerRadius: 10))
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
      } else {
        Text("Display")
          .font(.caption2)
          .foregroundStyle(.secondary)
      }
    }
  }

  private var ipadDisplay: some View {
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
