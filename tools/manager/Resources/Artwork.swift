// Render the project's vector assets to macOS bundle resources at build time.
import AppKit

let stage = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)
let resources = stage.appendingPathComponent("PectinManager.app/Contents/Resources")
let icons = stage.appendingPathComponent("Pectin.iconset")
try FileManager.default.createDirectory(at: icons, withIntermediateDirectories: false)

func render(_ asset: String, width: Int, height: Int, output: URL, tile: Bool = false) throws {
    guard let art = NSImage(contentsOfFile: asset),
          let pixels = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: width, pixelsHigh: height,
                                        bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
                                        colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0),
          let context = NSGraphicsContext(bitmapImageRep: pixels) else { fatalError("Cannot render \(asset)") }
    NSGraphicsContext.saveGraphicsState()
    defer { NSGraphicsContext.restoreGraphicsState() }
    NSGraphicsContext.current = context
    context.imageInterpolation = .high
    let rect = NSRect(x: 0, y: 0, width: width, height: height)
    let unit = rect.width / 100
    if tile {
        let bounds = rect.insetBy(dx: 6 * unit, dy: 6 * unit)
        let path = NSBezierPath(roundedRect: bounds, xRadius: 20 * unit, yRadius: 20 * unit)
        NSGradient(starting: NSColor(white: 0.20, alpha: 1),
                   ending: NSColor(white: 0.055, alpha: 1))!.draw(in: path, angle: -80)
    }
    let inset = tile ? 14 * unit : 0
    art.draw(in: rect.insetBy(dx: inset, dy: inset))
    try pixels.representation(using: .png, properties: [:])!.write(to: output)
}

for color in ["black", "white"] {
    try render("../../assets/pectin-\(color).svg", width: 508, height: 192,
               output: resources.appendingPathComponent("pectin-\(color).png"))
}
for size in [16, 32, 128, 256, 512] {
    for scale in [1, 2] {
        let name = "icon_\(size)x\(size)" + (scale == 2 ? "@2x" : "") + ".png"
        try render("../imager/ui/assets/pectin.svg", width: size * scale, height: size * scale,
                   output: icons.appendingPathComponent(name), tile: true)
    }
}
