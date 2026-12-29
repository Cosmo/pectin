import AppKit
let size = NSSize(width: 64, height: 64)
let image = NSImage(size: size, flipped: false) { r in
    NSGradient(starting: .systemIndigo, ending: .systemTeal)!
        .draw(in: NSBezierPath(roundedRect: r.insetBy(dx: 3, dy: 3), xRadius: 14, yRadius: 14), angle: 90)
    let config = NSImage.SymbolConfiguration(pointSize: 34, weight: .medium)
        .applying(.init(paletteColors: [.white]))
    let fan = NSImage(systemSymbolName: "fan.fill", accessibilityDescription: nil)!.withSymbolConfiguration(config)!
    fan.draw(in: NSRect(x: (r.width - fan.size.width) / 2, y: (r.height - fan.size.height) / 2,
                        width: fan.size.width, height: fan.size.height))
    return true
}
try! image.tiffRepresentation!.write(to: URL(fileURLWithPath: CommandLine.arguments[1]))
