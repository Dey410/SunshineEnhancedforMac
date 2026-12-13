import AppKit
import UniformTypeIdentifiers

/// Makes the covers devices show in their app list: PNG files, which is all the service accepts,
/// kept in the service's configuration folder.
@MainActor
enum AppCover {
  /// The size of the bundled desktop covers.
  static let size = CGSize(width: 600, height: 800)
  /// The longest side of a picture the user picks; larger ones are scaled down.
  static let maxPixels = 1200
  /// Starts the name of every file made here, so only those are ever deleted.
  nonisolated static let filePrefix = "app-"

  /// The path of the app bundle the given commands open, if it exists.
  static func bundlePath(in commands: [String]) -> String? {
    for command in commands {
      if let range = command.range(of: #"/[^"\n]+\.app"#, options: .regularExpression) {
        let path = String(command[range])
        if FileManager.default.fileExists(atPath: path) {
          return path
        }
      }
    }
    return nil
  }

  /// An app's icon. Some hosts return a generic placeholder from Icon Services, so prefer the
  /// app's own icon resource when present, without loading any executable code from the bundle.
  static func icon(at path: String) -> NSImage? {
    if let bundle = Bundle(path: path),
       let name = bundle.object(forInfoDictionaryKey: "CFBundleIconFile") as? String,
       !name.isEmpty, !name.contains("/"),
       let image = bundle.image(forResource: name), image.isValid {
      return image
    }
    let image = NSWorkspace.shared.icon(forFile: path)
    return image.isValid ? image : nil
  }

  /// A cover with an app's icon over a background in the icon's own colour.
  static func png(forAppAt path: String) -> Data? {
    guard let icon = icon(at: path), let context = context(width: Int(size.width), height: Int(size.height)) else {
      return nil
    }
    let iconSide: CGFloat = 340
    let iconRect = CGRect(x: (size.width - iconSide) / 2, y: (size.height - iconSide) / 2, width: iconSide, height: iconSide)
    let hue = averageColor(of: icon)
    let top = shade(hue, saturation: 0.75, brightness: 0.42)
    let bottom = shade(hue, saturation: 0.85, brightness: 0.14)

    NSGraphicsContext.saveGraphicsState()
    defer { NSGraphicsContext.restoreGraphicsState() }
    NSGraphicsContext.current = NSGraphicsContext(cgContext: context, flipped: false)
    NSGradient(starting: bottom, ending: top)?.draw(in: CGRect(origin: .zero, size: size), angle: 70)
    NSColor.white.withAlphaComponent(0.06).setFill()
    NSBezierPath(ovalIn: CGRect(x: 330, y: 500, width: 400, height: 400)).fill()
    NSColor.black.withAlphaComponent(0.12).setFill()
    NSBezierPath(ovalIn: CGRect(x: -170, y: -160, width: 480, height: 480)).fill()
    let shadow = NSShadow()
    shadow.shadowColor = .black.withAlphaComponent(0.35)
    shadow.shadowBlurRadius = 28
    shadow.shadowOffset = NSSize(width: 0, height: -14)
    shadow.set()
    icon.draw(in: iconRect, from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: true,
              hints: [.interpolation: NSImageInterpolation.high.rawValue])
    return context.makeImage().flatMap(encode)
  }

  /// A picture the user picked, as PNG and no larger than devices need.
  static func png(fromImageAt url: URL) -> Data? {
    CGImageSourceCreateWithURL(url as CFURL, nil).flatMap { scaled($0, maxPixels: maxPixels) }.flatMap(encode)
  }

  /// A cover scaled down for a list. Covers can be many times larger than they are shown.
  nonisolated static func thumbnail(of data: Data, maxPixels: Int) -> CGImage? {
    CGImageSourceCreateWithData(data as CFData, nil).flatMap { scaled($0, maxPixels: maxPixels) }
  }

  private nonisolated static func scaled(_ source: CGImageSource, maxPixels: Int) -> CGImage? {
    let options: [CFString: Any] = [
      kCGImageSourceCreateThumbnailFromImageAlways: true,
      kCGImageSourceCreateThumbnailWithTransform: true,
      kCGImageSourceThumbnailMaxPixelSize: maxPixels,
    ]
    return CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary)
  }

  private static func encode(_ image: CGImage) -> Data? {
    NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])
  }

  private static func context(width: Int, height: Int) -> CGContext? {
    CGContext(data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0,
              space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
  }

  /// The colour an icon has most of: its pixels averaged, with vivid ones counting more, so a
  /// white plate around a blue mark still gives blue.
  private static func averageColor(of image: NSImage) -> NSColor {
    let side = 32
    guard let context = context(width: side, height: side) else {
      return .darkGray
    }
    NSGraphicsContext.saveGraphicsState()
    NSGraphicsContext.current = NSGraphicsContext(cgContext: context, flipped: false)
    image.draw(in: CGRect(x: 0, y: 0, width: side, height: side))
    NSGraphicsContext.restoreGraphicsState()
    guard let data = context.data else {
      return .darkGray
    }
    let pixels = data.bindMemory(to: UInt8.self, capacity: context.bytesPerRow * side)
    var sum = (red: 0.0, green: 0.0, blue: 0.0)
    var total = 0.0
    for y in 0..<side {
      for x in 0..<side {
        let pixel = pixels + y * context.bytesPerRow + x * 4
        guard pixel[3] > 0 else {
          continue
        }
        // Premultiplied, so each already counts by its opacity.
        let (red, green, blue) = (Double(pixel[0]) / 255, Double(pixel[1]) / 255, Double(pixel[2]) / 255)
        let weight = max(red, green, blue) - min(red, green, blue) + 0.02
        sum.red += red * weight
        sum.green += green * weight
        sum.blue += blue * weight
        total += weight
      }
    }
    guard total > 0 else {
      return .darkGray
    }
    return NSColor(srgbRed: sum.red / total, green: sum.green / total, blue: sum.blue / total, alpha: 1)
  }

  /// A dark shade of a colour. One with hardly any colour of its own stays grey.
  private static func shade(_ color: NSColor, saturation: CGFloat, brightness: CGFloat) -> NSColor {
    let grey = color.saturationComponent < 0.12
    return NSColor(colorSpace: .sRGB, hue: color.hueComponent, saturation: grey ? 0.08 : saturation * min(1, color.saturationComponent + 0.35),
                   brightness: brightness, alpha: 1)
  }
}
