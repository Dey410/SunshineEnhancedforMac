// Generates the macOS app icon for Sunshine Enhanced for Mac:
// Apple-blue monoline MacBook + overlapping iPad with a warm golden mini-sun on the standard
// 1024pt macOS continuous-squircle icon grid (824pt body, 100pt margin).
//
// Usage (from the repo root):
//   swift src_assets/macos/build/make-icon.swift /tmp/sunshine-enhanced.iconset
//   iconutil -c icns -o src_assets/macos/build/sunshine-enhanced.icns /tmp/sunshine-enhanced.iconset
import AppKit
import CoreGraphics
import Foundation
import ImageIO
import SwiftUI

let srgb = CGColorSpace(name: CGColorSpace.sRGB)!

func rgba(_ hex: UInt32, _ alpha: CGFloat = 1.0) -> CGColor {
  CGColor(
    colorSpace: srgb,
    components: [
      CGFloat((hex >> 16) & 0xFF) / 255.0,
      CGFloat((hex >> 8) & 0xFF) / 255.0,
      CGFloat(hex & 0xFF) / 255.0,
      alpha,
    ]
  )!
}

func drawLinearGradient(
  _ ctx: CGContext,
  colors: [CGColor],
  locations: [CGFloat],
  start: CGPoint,
  end: CGPoint
) {
  let grad = CGGradient(colorsSpace: srgb, colors: colors as CFArray, locations: locations)!
  ctx.drawLinearGradient(
    grad,
    start: start,
    end: end,
    options: [.drawsBeforeStartLocation, .drawsAfterEndLocation]
  )
}

func drawRadialGradient(
  _ ctx: CGContext,
  colors: [CGColor],
  locations: [CGFloat],
  center: CGPoint,
  radius: CGFloat
) {
  let grad = CGGradient(colorsSpace: srgb, colors: colors as CFArray, locations: locations)!
  ctx.drawRadialGradient(
    grad,
    startCenter: center,
    startRadius: 0,
    endCenter: center,
    endRadius: radius,
    options: [.drawsAfterEndLocation]
  )
}

func roundedRectPath(_ rect: CGRect, radius: CGFloat) -> CGPath {
  CGPath(roundedRect: rect, cornerWidth: radius, cornerHeight: radius, transform: nil)
}

/// Renders the full-bleed 1024x1024 artwork (blue gradient + monoline MacBook & iPad + golden sun).
func drawArtwork(in ctx: CGContext) {
  // Classic Apple Sky-to-Cobalt utility gradient
  drawLinearGradient(
    ctx,
    colors: [rgba(0x47B2FF), rgba(0x2482F5), rgba(0x155CD9)],
    locations: [0.0, 0.52, 1.0],
    start: CGPoint(x: 512, y: 0),
    end: CGPoint(x: 512, y: 1024)
  )

  // Soft overhead skylight sheen
  drawRadialGradient(
    ctx,
    colors: [rgba(0xFFFFFF, 0.16), rgba(0xFFFFFF, 0.0)],
    locations: [0.0, 1.0],
    center: CGPoint(x: 420, y: 120),
    radius: 560
  )

  let white = rgba(0xFFFFFF)
  let strokeW: CGFloat = 34.0

  // --- Back: Crisp White Monoline MacBook (top-left) ---
  let screenRect = CGRect(x: 162, y: 218, width: 534, height: 364)
  let screenPath = roundedRectPath(screenRect, radius: 36)

  ctx.saveGState()
  ctx.addPath(screenPath)
  ctx.setFillColor(rgba(0xFFFFFF, 0.13))
  ctx.fillPath()
  ctx.restoreGState()

  ctx.saveGState()
  ctx.setStrokeColor(white)
  ctx.setLineWidth(strokeW)
  ctx.setLineCap(.round)
  ctx.setLineJoin(.round)

  ctx.addPath(screenPath)
  ctx.strokePath()

  // Sleek MacBook base lip
  let baseY = screenRect.maxY + 2
  ctx.beginPath()
  ctx.move(to: CGPoint(x: screenRect.minX - 54, y: baseY))
  ctx.addLine(to: CGPoint(x: screenRect.maxX + 54, y: baseY))
  ctx.strokePath()
  ctx.restoreGState()

  // --- Front: Overlapping Landscape iPad (lower-right, solid expanded gradient knockout!) ---
  let padRect = CGRect(x: 438, y: 458, width: 462, height: 350)
  let padPath = roundedRectPath(padRect, radius: 44)
  let knockoutExpand = strokeW / 2 + 22
  let knockoutPath = roundedRectPath(
    padRect.insetBy(dx: -knockoutExpand, dy: -knockoutExpand),
    radius: 44 + knockoutExpand
  )

  ctx.saveGState()
  ctx.addPath(knockoutPath)
  ctx.clip()
  drawLinearGradient(
    ctx,
    colors: [rgba(0x47B2FF), rgba(0x2482F5), rgba(0x155CD9)],
    locations: [0.0, 0.52, 1.0],
    start: CGPoint(x: 512, y: 0),
    end: CGPoint(x: 512, y: 1024)
  )
  drawRadialGradient(
    ctx,
    colors: [rgba(0xFFFFFF, 0.16), rgba(0xFFFFFF, 0.0)],
    locations: [0.0, 1.0],
    center: CGPoint(x: 420, y: 120),
    radius: 560
  )
  ctx.restoreGState()

  // Elevated translucent glass interior for front iPad
  ctx.saveGState()
  ctx.setShadow(offset: CGSize(width: -4, height: -10), blur: 24, color: rgba(0x0A2A6E, 0.28))
  ctx.addPath(padPath)
  ctx.setFillColor(rgba(0xFFFFFF, 0.22))
  ctx.fillPath()
  ctx.restoreGState()

  // Subtle clean white glass-glint lines inside iPad screen
  ctx.saveGState()
  ctx.addPath(padPath)
  ctx.clip()
  ctx.setStrokeColor(rgba(0xFFFFFF, 0.34))
  ctx.setLineWidth(18.0)
  ctx.setLineCap(.round)
  let gx = padRect.minX + padRect.width * 0.16
  let gy = padRect.minY + padRect.height * 0.24
  ctx.beginPath()
  ctx.move(to: CGPoint(x: gx, y: gy + 54))
  ctx.addLine(to: CGPoint(x: gx + 54, y: gy))
  ctx.move(to: CGPoint(x: gx + 44, y: gy + 70))
  ctx.addLine(to: CGPoint(x: gx + 82, y: gy + 32))
  ctx.strokePath()
  ctx.restoreGState()

  // Crisp bright white iPad outline + home indicator
  ctx.saveGState()
  ctx.addPath(padPath)
  ctx.setStrokeColor(white)
  ctx.setLineWidth(strokeW)
  ctx.setLineJoin(.round)
  ctx.strokePath()

  ctx.setStrokeColor(rgba(0xFFFFFF, 0.92))
  ctx.setLineWidth(20.0)
  ctx.setLineCap(.round)
  ctx.beginPath()
  ctx.move(to: CGPoint(x: padRect.midX - 58, y: padRect.maxY - 50))
  ctx.addLine(to: CGPoint(x: padRect.midX + 58, y: padRect.maxY - 50))
  ctx.strokePath()
  ctx.restoreGState()

  // Warm golden mini-sun tucked neatly in upper-right breathing space
  let sx: CGFloat = 796
  let sy: CGFloat = 264
  ctx.saveGState()
  ctx.setFillColor(rgba(0xFFE07D))
  ctx.fillEllipse(in: CGRect(x: sx - 28, y: sy - 28, width: 56, height: 56))
  ctx.setStrokeColor(rgba(0xFFE07D, 0.96))
  ctx.setLineWidth(16.0)
  ctx.setLineCap(.round)
  for deg in stride(from: CGFloat(0), to: 360, by: 45) {
    let rad = deg * .pi / 180.0
    ctx.beginPath()
    ctx.move(to: CGPoint(x: sx + cos(rad) * 48, y: sy + sin(rad) * 48))
    ctx.addLine(to: CGPoint(x: sx + cos(rad) * 64, y: sy + sin(rad) * 64))
    ctx.strokePath()
  }
  ctx.restoreGState()
}

/// Renders the master 1024x1024 macOS squircle icon with official 824pt body, 100pt transparent
/// margin, Apple continuous superellipse mask, subtle drop shadow, and top-to-bottom specular rim.
func renderMasterIcon() -> CGImage {
  let size = 1024
  let ctx = CGContext(
    data: nil,
    width: size,
    height: size,
    bitsPerComponent: 8,
    bytesPerRow: 0,
    space: srgb,
    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
  )!
  ctx.interpolationQuality = .high
  ctx.setAllowsAntialiasing(true)
  ctx.setShouldAntialias(true)

  // Flip to top-left origin so drawing matches artwork coordinates directly.
  ctx.translateBy(x: 0, y: CGFloat(size))
  ctx.scaleBy(x: 1, y: -1)

  // Standard Apple macOS icon grid: 824x824 body centered in 1024x1024 canvas.
  let bodyRect = CGRect(x: 100, y: 100, width: 824, height: 824)
  let squirclePath = RoundedRectangle(cornerRadius: 185.4, style: .continuous).path(in: bodyRect).cgPath

  // Subtle authentic macOS icon shadow (drawn inside the 100pt transparent canvas margin).
  ctx.saveGState()
  ctx.setShadow(offset: CGSize(width: 0, height: -14), blur: 26, color: rgba(0x000000, 0.28))
  ctx.addPath(squirclePath)
  ctx.setFillColor(rgba(0x1E74E8))
  ctx.fillPath()
  ctx.restoreGState()

  // Clip to continuous squircle and draw the 1024x1024 artwork scaled into the 824x824 body.
  ctx.saveGState()
  ctx.addPath(squirclePath)
  ctx.clip()

  ctx.saveGState()
  ctx.translateBy(x: bodyRect.minX, y: bodyRect.minY)
  ctx.scaleBy(x: bodyRect.width / 1024.0, y: bodyRect.height / 1024.0)
  drawArtwork(in: ctx)
  ctx.restoreGState()

  // Subtle top-to-bottom inner glass rim highlight matching native macOS icons.
  let insetPath = RoundedRectangle(cornerRadius: 183.4, style: .continuous)
    .path(in: bodyRect.insetBy(dx: 2, dy: 2))
    .cgPath
  let rimStroke = insetPath.copy(strokingWithWidth: 4.0, lineCap: .butt, lineJoin: .round, miterLimit: 10)
  ctx.addPath(rimStroke)
  ctx.clip()
  drawLinearGradient(
    ctx,
    colors: [rgba(0xFFFFFF, 0.36), rgba(0xFFFFFF, 0.04), rgba(0x000000, 0.16)],
    locations: [0.0, 0.45, 1.0],
    start: CGPoint(x: 512, y: bodyRect.minY),
    end: CGPoint(x: 512, y: bodyRect.maxY)
  )

  ctx.restoreGState()
  return ctx.makeImage()!
}

func downscale(_ master: CGImage, pixels: Int) -> CGImage {
  if pixels == master.width {
    return master
  }
  let ctx = CGContext(
    data: nil,
    width: pixels,
    height: pixels,
    bitsPerComponent: 8,
    bytesPerRow: 0,
    space: srgb,
    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
  )!
  ctx.interpolationQuality = .high
  ctx.draw(master, in: CGRect(x: 0, y: 0, width: pixels, height: pixels))
  return ctx.makeImage()!
}

let args = CommandLine.arguments
guard args.count == 2 else {
  FileHandle.standardError.write("usage: make-icon.swift <out.iconset>\n".data(using: .utf8)!)
  exit(1)
}

let outDir = URL(fileURLWithPath: args[1])
try FileManager.default.createDirectory(at: outDir, withIntermediateDirectories: true)

let master = renderMasterIcon()
let variants: [(name: String, pixels: Int)] = [
  ("16x16", 16), ("16x16@2x", 32), ("32x32", 32), ("32x32@2x", 64), ("128x128", 128),
  ("128x128@2x", 256), ("256x256", 256), ("256x256@2x", 512), ("512x512", 512), ("512x512@2x", 1024),
]

for variant in variants {
  let url = outDir.appendingPathComponent("icon_\(variant.name).png")
  let dest = CGImageDestinationCreateWithURL(url as CFURL, "public.png" as CFString, 1, nil)!
  CGImageDestinationAddImage(dest, downscale(master, pixels: variant.pixels), nil)
  guard CGImageDestinationFinalize(dest) else { fatalError("failed to write \(url.path)") }
}
