import Foundation
import IOKit

public struct Board: Sendable {
    public let model, chip, memory, os, build, arch, firmware: String
    public let simulated: Bool

    public var title: String { String(model.prefix { $0 != "(" }).trimmingCharacters(in: .whitespaces) }
    public var image: String? {
        if title.contains("500+") { return "RaspberryPi500Plus" }
        if title.contains("500") { return "RaspberryPi500" }
        if title.contains("CM5") { return "RaspberryPiCM5" }
        return title == "Raspberry Pi 5" ? "RaspberryPi5" : nil
    }

    public static func read(simulated: Bool) -> Board {
        if simulated {
            return Board(model: "Raspberry Pi 5 (Model B, Rev 1.0)", chip: "BCM2712", memory: "8 GB",
                         os: "27.2.1", build: "26B131", arch: "ARM64", firmware: "Simulated", simulated: true)
        }
        let system = ProcessInfo.processInfo
        let v = system.operatingSystemVersion
        let plist = NSDictionary(contentsOfFile: "/System/Library/CoreServices/SystemVersion.plist")
        #if arch(arm64)
        let arch = "ARM64"
        #else
        let arch = "x86_64"
        #endif
        return Board(model: property("product", "product-name") ?? "Unknown board",
                     chip: property("product", "product-soc-name") ?? "Unknown",
                     memory: ByteCountFormatter.string(fromByteCount: Int64(system.physicalMemory), countStyle: .memory),
                     os: "\(v.majorVersion).\(v.minorVersion).\(v.patchVersion)",
                     build: plist?["ProductBuildVersion"] as? String ?? "Unknown",
                     arch: arch, firmware: property("chosen", "system-firmware-version") ?? "Unknown",
                     simulated: false)
    }

    private static func property(_ path: String, _ name: String) -> String? {
        let entry = IORegistryEntryFromPath(kIOMainPortDefault, "IODeviceTree:/" + path)
        guard entry != 0 else { return nil }
        defer { IOObjectRelease(entry) }
        let value = IORegistryEntryCreateCFProperty(entry, name as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue()
        if let bytes = value as? Data {
            return String(data: bytes.prefix { $0 != 0 }, encoding: .utf8)
        }
        return value as? String
    }
}

public struct Volume: Equatable, Sendable {
    public let device: String
    public let root, partition, volume: UUID
    public let path: URL?
    public let writable: Bool
    public var mounted: Bool { path != nil }
    var identity: String { [device, root.uuidString, partition.uuidString, volume.uuidString].joined(separator: ":") }

    public init(device: String, root: UUID, partition: UUID, volume: UUID, path: URL?, writable: Bool) {
        self.device = device
        self.root = root
        self.partition = partition
        self.volume = volume
        self.path = path
        self.writable = writable
    }

    public init(report: String) throws {
        let fields = report.split(separator: "\n", omittingEmptySubsequences: false).map(String.init)
        guard fields.count == 6, fields[0].range(of: #"^disk[0-9]+s[0-9]+$"#, options: .regularExpression) != nil,
              let root = UUID(uuidString: fields[1]), let part = UUID(uuidString: fields[2]),
              let volume = UUID(uuidString: fields[3]), ["true", "false"].contains(fields[4]),
              fields[5].isEmpty || (fields[5].hasPrefix("/Volumes/") && fields[5].split(separator: "/").count == 2
                                    && ![".", ".."].contains(String(fields[5].dropFirst(9)))) else {
            throw ManagerError("Cannot identify a unique BOOT volume.")
        }
        self.init(device: fields[0], root: root, partition: part, volume: volume,
                  path: fields[5].isEmpty ? nil : URL(fileURLWithPath: fields[5], isDirectory: true),
                  writable: fields[4] == "true" && !fields[5].isEmpty)
    }
}
