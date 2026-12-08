import AppKit
import CoreGraphics

/// Renders the custom Sunshine Enhanced macOS menu bar template icon matching the app's
/// MacBook + overlapping landscape iPad + mini-sun brand mark from `make-icon.swift`.
enum MenuBarIcon {
  private static let size = NSSize(width: 22, height: 18)

  /// Crisp monochrome template `NSImage` for the given service tone.
  static func image(for tone: StatusSummary.Tone) -> NSImage {
    let img = NSImage(size: size, flipped: true) { rect in
      guard let ctx = NSGraphicsContext.current?.cgContext else { return false }
      draw(tone: tone, in: ctx, bounds: rect)
      return true
    }
    img.isTemplate = true
    return img
  }

  private static func draw(tone: StatusSummary.Tone, in ctx: CGContext, bounds: CGRect) {
    ctx.saveGState()
    ctx.setAllowsAntialiasing(true)
    ctx.setShouldAntialias(true)

    let alpha: CGFloat = switch tone {
    case .busy: 0.55
    case .stopped: 0.45
    default: 1.0
    }
    let ink = CGColor(gray: 0.0, alpha: alpha)
    let strokeW: CGFloat = 1.35

    // Render into a transparency layer so destination-out knockouts cut cleanly into the icon
    // without disturbing any background beneath the status item.
    ctx.beginTransparencyLayer(auxiliaryInfo: nil)

    // --- Back: Monoline MacBook (upper-left) ---
    let screenRect = CGRect(x: 2.0, y: 2.8, width: 11.4, height: 7.7)
    let screenPath = CGPath(roundedRect: screenRect, cornerWidth: 1.6, cornerHeight: 1.6, transform: nil)
    ctx.saveGState()
    ctx.setStrokeColor(ink)
    ctx.setLineWidth(strokeW)
    ctx.setLineCap(.round)
    ctx.setLineJoin(.round)
    ctx.addPath(screenPath)
    ctx.strokePath()

    // MacBook base lip
    let baseY = screenRect.maxY + 0.9
    ctx.beginPath()
    ctx.move(to: CGPoint(x: 0.9, y: baseY))
    ctx.addLine(to: CGPoint(x: 14.5, y: baseY))
    ctx.strokePath()
    ctx.restoreGState()

    // --- Upper-right badge: Mini-sun (running/streaming/paused/busy) or Problem badge ---
    switch tone {
    case .running, .streaming, .paused, .busy:
      drawSun(at: CGPoint(x: 17.8, y: 4.3), color: ink, in: ctx)
    case .problem:
      drawProblemBadge(at: CGPoint(x: 17.8, y: 4.3), color: ink, in: ctx)
    case .stopped:
      // Omit sun rays when service is stopped so the inactive state reads immediately.
      break
    }

    // --- Front: Overlapping landscape iPad (lower-right) with clean knockout separation ---
    let padRect = CGRect(x: 8.6, y: 7.5, width: 11.4, height: 8.2)
    let knockoutRect = padRect.insetBy(dx: -1.35, dy: -1.35)
    let knockoutPath = CGPath(roundedRect: knockoutRect, cornerWidth: 3.0, cornerHeight: 3.0, transform: nil)
    ctx.saveGState()
    ctx.setBlendMode(.clear)
    ctx.addPath(knockoutPath)
    ctx.fillPath()
    ctx.restoreGState()

    let padPath = CGPath(roundedRect: padRect, cornerWidth: 2.0, cornerHeight: 2.0, transform: nil)

    switch tone {
    case .streaming:
      // Filled active iPad silhouette with knocked-out home bar to signal an active stream.
      ctx.saveGState()
      ctx.setFillColor(ink)
      ctx.addPath(padPath)
      ctx.fillPath()
      ctx.setBlendMode(.clear)
      ctx.setLineWidth(1.15)
      ctx.setLineCap(.round)
      ctx.beginPath()
      ctx.move(to: CGPoint(x: padRect.midX - 2.1, y: padRect.maxY - 2.1))
      ctx.addLine(to: CGPoint(x: padRect.midX + 2.1, y: padRect.maxY - 2.1))
      ctx.strokePath()
      ctx.restoreGState()

    case .paused:
      // Outlined iPad with crisp pause bars centered inside.
      ctx.saveGState()
      ctx.setStrokeColor(ink)
      ctx.setLineWidth(strokeW)
      ctx.setLineJoin(.round)
      ctx.addPath(padPath)
      ctx.strokePath()

      ctx.setFillColor(ink)
      ctx.fill(CGRect(x: padRect.midX - 1.9, y: padRect.midY - 1.8, width: 1.3, height: 3.6))
      ctx.fill(CGRect(x: padRect.midX + 0.6, y: padRect.midY - 1.8, width: 1.3, height: 3.6))
      ctx.restoreGState()

    case .running, .busy, .stopped, .problem:
      // Crisp monoline iPad outline + home indicator bar.
      ctx.saveGState()
      ctx.setStrokeColor(ink)
      ctx.setLineWidth(strokeW)
      ctx.setLineJoin(.round)
      ctx.addPath(padPath)
      ctx.strokePath()

      ctx.setLineWidth(1.0)
      ctx.setLineCap(.round)
      ctx.beginPath()
      ctx.move(to: CGPoint(x: padRect.midX - 1.9, y: padRect.maxY - 2.0))
      ctx.addLine(to: CGPoint(x: padRect.midX + 1.9, y: padRect.maxY - 2.0))
      ctx.strokePath()
      ctx.restoreGState()
    }

    ctx.endTransparencyLayer()
    ctx.restoreGState()
  }

  private static func drawSun(at center: CGPoint, color: CGColor, in ctx: CGContext) {
    ctx.saveGState()
    ctx.setFillColor(color)
    let coreRadius: CGFloat = 1.35
    ctx.fillEllipse(in: CGRect(x: center.x - coreRadius, y: center.y - coreRadius,
                               width: coreRadius * 2, height: coreRadius * 2))
    ctx.setStrokeColor(color)
    ctx.setLineWidth(0.95)
    ctx.setLineCap(.round)
    let innerR: CGFloat = 2.25
    let outerR: CGFloat = 3.15
    for step in 0..<8 {
      let rad = CGFloat(step) * (.pi / 4.0)
      ctx.beginPath()
      ctx.move(to: CGPoint(x: center.x + cos(rad) * innerR, y: center.y + sin(rad) * innerR))
      ctx.addLine(to: CGPoint(x: center.x + cos(rad) * outerR, y: center.y + sin(rad) * outerR))
      ctx.strokePath()
    }
    ctx.restoreGState()
  }

  private static func drawProblemBadge(at center: CGPoint, color: CGColor, in ctx: CGContext) {
    ctx.saveGState()
    let radius: CGFloat = 3.1
    ctx.setFillColor(color)
    ctx.fillEllipse(in: CGRect(x: center.x - radius, y: center.y - radius, width: radius * 2, height: radius * 2))

    // Knock out crisp "!" mark
    ctx.setBlendMode(.clear)
    ctx.setStrokeColor(CGColor(gray: 0, alpha: 1))
    ctx.setLineWidth(1.1)
    ctx.setLineCap(.round)
    ctx.beginPath()
    ctx.move(to: CGPoint(x: center.x, y: center.y - 1.5))
    ctx.addLine(to: CGPoint(x: center.x, y: center.y + 0.15))
    ctx.strokePath()
    ctx.fillEllipse(in: CGRect(x: center.x - 0.55, y: center.y + 1.0, width: 1.1, height: 1.1))
    ctx.restoreGState()
  }
}
