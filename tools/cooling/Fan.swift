// Shared by the preference pane and the tool: config file, SMC and telemetry.
import Foundation
import IOKit

struct Point: Equatable { var temp: Int; var level: Int }
typealias Curve = [Point] // empty means the firmware curve

enum Limits {
    static let temps = 30...80
    static let minSpin = 75
}

func parseCurve(_ text: String) -> Curve? {
    if text.isEmpty { return [] }
    let points = text.split(separator: ",").compactMap { pair -> Point? in
        let v = pair.split(separator: ":").compactMap { Int($0) }
        return v.count == 2 ? Point(temp: v[0], level: v[1]) : nil
    }
    guard points.count == 4 else { return nil }
    for (i, p) in points.enumerated() {
        guard Limits.temps.contains(p.temp), p.level == 0 || (Limits.minSpin...255).contains(p.level) else { return nil }
        if i > 0, p.temp <= points[i - 1].temp || p.level < points[i - 1].level { return nil }
    }
    return points
}

func format(_ curve: Curve) -> String { curve.map { "\($0.temp):\($0.level)" }.joined(separator: ",") }

struct Config: Equatable {
    static let path = "/Library/Application Support/PectinFan/config"
    static let quiet = parseCurve("60:75,68:95,74:110,78:160")!

    var schedule = true
    var from = 23
    var to = 9
    var day: Curve = []
    var night: Curve = Config.quiet

    var text: String {
        "schedule=\(schedule ? 1 : 0)\nfrom=\(from)\nto=\(to)\nday=\(format(day))\nnight=\(format(night))\n"
    }

    static func parse(_ text: String) -> Config? {
        var c = Config()
        for line in text.split(separator: "\n") {
            let kv = line.split(separator: "=", maxSplits: 1, omittingEmptySubsequences: false).map(String.init)
            guard kv.count == 2 else { return nil }
            switch kv[0] {
            case "schedule": c.schedule = kv[1] == "1"
            case "from", "to":
                guard let h = Int(kv[1]), (0...23).contains(h) else { return nil }
                if kv[0] == "from" { c.from = h } else { c.to = h }
            case "day", "night":
                guard let curve = parseCurve(kv[1]) else { return nil }
                if kv[0] == "day" { c.day = curve } else { c.night = curve }
            default: return nil
            }
        }
        return c
    }

    static func load() -> Config? { (try? String(contentsOfFile: path, encoding: .utf8)).flatMap(parse) }

    // Written in place: admins may write the file but not its directory.
    func save() throws {
        let file = try FileHandle(forWritingTo: URL(fileURLWithPath: Config.path))
        try file.truncate(atOffset: 0)
        try file.write(contentsOf: Data(text.utf8))
        try file.close()
    }

    func isNight(hour: Int) -> Bool {
        guard schedule else { return false }
        return from <= to ? hour >= from && hour < to : hour >= from || hour < to
    }

    func active(hour: Int) -> Curve { isNight(hour: hour) ? night : day }
}

// The F0Cv key: four C/level pairs, zeros for the firmware curve.
struct SMC {
    private var connection: io_connect_t = 0

    init?() {
        let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSMC"))
        guard service != 0 else { return nil }
        defer { IOObjectRelease(service) }
        guard IOServiceOpen(service, mach_task_self_, 0, &connection) == KERN_SUCCESS else { return nil }
    }

    private func call(command: UInt8, bytes: [UInt8]) -> [UInt8]? {
        var input = [UInt8](repeating: 0, count: 80)
        var output = input
        var size = output.count
        func put(_ value: UInt32, _ offset: Int) {
            withUnsafeBytes(of: value) { for (i, b) in $0.enumerated() { input[offset + i] = b } }
        }
        func code(_ s: String) -> UInt32 { s.utf8.reduce(0) { $0 << 8 | UInt32($1) } }
        put(code("F0Cv"), 0)
        put(8, 28)
        put(code("hex_"), 32)
        input[42] = command
        for (i, b) in bytes.enumerated() { input[48 + i] = b }
        let kr = IOConnectCallStructMethod(connection, 2, &input, input.count, &output, &size)
        guard kr == KERN_SUCCESS, output[40] == 0 else { return nil }
        return Array(output[48..<56])
    }

    func read() -> Curve? {
        guard let b = call(command: 5, bytes: []) else { return nil }
        if b[0] == 0 { return [] }
        return (0..<4).map { Point(temp: Int(b[2 * $0]), level: Int(b[2 * $0 + 1])) }
    }

    func write(_ curve: Curve) -> Bool {
        var bytes = curve.flatMap { [UInt8($0.temp), UInt8($0.level)] }
        if bytes.isEmpty { bytes = [UInt8](repeating: 0, count: 8) }
        return call(command: 6, bytes: bytes) != nil
    }
}

struct Telemetry {
    var temp: Double?
    var rpm: Int?
    var level: Int?
    var firmware: Curve?
    var supported = false

    static func read() -> Telemetry {
        var t = Telemetry()
        let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOPlatformExpert"))
        guard service != 0 else { return t }
        defer { IOObjectRelease(service) }
        func value(_ key: String) -> Any? {
            IORegistryEntryCreateCFProperty(service, key as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue()
        }
        t.temp = (value("Pi5SoCTemperatureMilliC") as? Int).map { Double($0) / 1000 }
        t.rpm = value("Pi5FanTach") as? Int
        t.level = value("Pi5FanLevel") as? Int
        t.firmware = (value("Pi5FanFirmwareCurve") as? String).flatMap {
            // The firmware curve may use levels below the user minimum.
            let p = $0.split(separator: ",").compactMap { pair -> Point? in
                let v = pair.split(separator: ":").compactMap { Int($0) }
                return v.count == 2 ? Point(temp: v[0], level: v[1]) : nil
            }
            return p.count == 4 ? p : nil
        }
        t.supported = t.firmware != nil
        return t
    }
}
