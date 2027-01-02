import Foundation
import CryptoKit

public struct InstalledPair: Codable, Sendable {
    public let kernel, driver: String
    var firmware: [String: String]?
    // Keep only fingerprints in preferences. The live stub permits a timestamp-only comparison.
    var stub: Data?
    enum CodingKeys: CodingKey { case kernel, driver, firmware }

    public func state(for update: NetworkUpdate) -> PairState? {
        let c = update.catalog
        guard [c.previousKernel, c.kernel].contains(kernel),
              [c.previousDriver, c.driver].contains(driver) else { return nil }
        let target = kernel == c.kernel && driver == c.driver
        let original = kernel == c.previousKernel && driver == c.previousDriver
        if let previous = c.previousFirmware {
            guard var current = firmware else { return nil }
            if target && current == c.firmware { return .new }
            if let stub, let stamp = c.previousStamp,
               let normalized = try? PairStore.normalizedStub(stub, stamp: stamp),
               normalized.sha256 == previous[PairStore.stubName] {
                current[PairStore.stubName] = normalized.sha256
            }
            if original && current == previous { return .old }
            guard current.allSatisfy({ previous[$0.key] == $0.value || c.firmware[$0.key] == $0.value }) else { return nil }
            return .mixed
        }
        return target ? .new : original ? .old : .mixed
    }
}

public struct Recovery: Identifiable, Sendable {
    public let id, version, before, after: String
    public let previous, target: InstalledPair
    init(_ id: String, _ catalog: Catalog) {
        self.id = id
        version = catalog.version
        before = catalog.previousKernel
        after = catalog.kernel
        previous = InstalledPair(kernel: catalog.previousKernel, driver: catalog.previousDriver,
                                 firmware: catalog.previousFirmware)
        target = InstalledPair(kernel: catalog.kernel, driver: catalog.driver, firmware: catalog.firmware)
    }
}

// Store both pairs on APFS, away from the space-constrained BOOT partition.
// Only the signed descriptor is persistent metadata. Re-read and verify it even offline.
enum PairStore {
    static let bundle = "PectinMetal.bundle/Contents/"
    static let exe = "MacOS/PectinMetal"
    static let installed = URL(fileURLWithPath: "/Library/GPUBundles/" + bundle)
    static let driver = URL(fileURLWithPath: "/System/Library/CoreServices/CoreTypes.bundle/Contents/Library/" + bundle + exe)
    static let limit = 128 << 20

    static func read(_ url: URL, limit: Int = limit) throws -> Data {
        let fd = open(url.path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)
        guard fd >= 0 else { throw ManagerError("Cannot open \(url.lastPathComponent).") }
        let handle = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
        defer { try? handle.close() }
        var info = stat()
        try require(fstat(fd, &info) == 0 && info.st_mode & S_IFMT == S_IFREG &&
                    (1...limit).contains(Int(info.st_size)), "Unexpected update file size or type.")
        let data = try handle.read(upToCount: limit + 1) ?? Data()
        try require(data.count == info.st_size, "The file changed during verification.")
        return data
    }

    static func selector(_ config: String) throws -> String {
        try PairKit.match(#"(?m)^[ \t]*kernel[ \t]*=[ \t]*(kernel_2712\.img|pk[0-9a-f]{16}\.img)[ \t]*(?:#.*)?$"#,
                          in: config)[0]
    }

    // The Imager profile permits only TF-A's build timestamp to differ.
    static func normalizedStub(_ stub: Data, stamp: String) throws -> Data {
        let marker = Data("Built : ".utf8)
        let pattern = #"^[0-2][0-9]:[0-5][0-9]:[0-5][0-9], [A-Z][a-z]{2} [ 0-3][0-9] [0-9]{4}\z"#
        guard let start = stub.range(of: marker)?.upperBound,
              stamp.range(of: pattern, options: .regularExpression) != nil,
              start + stamp.utf8.count < stub.count, stub[start + stamp.utf8.count] == 0,
              stub.range(of: marker, in: start..<stub.count) == nil else { throw ManagerError("Unknown TF-A firmware.") }
        let range = start..<(start + stamp.utf8.count)
        try require(String(decoding: stub[range], as: UTF8.self).range(of: pattern, options: .regularExpression) != nil,
                    "Invalid firmware timestamp.")
        var data = stub
        data.replaceSubrange(range, with: stamp.utf8)
        return data
    }

    static let stubName = "armstub8-2712.bin"
    static let firmwareLimit = 2 << 20

    static func inventory(_ boot: URL) throws -> [String: Data] {
        let overlays = boot.appendingPathComponent("overlays")
        let attrs = try overlays.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
        try require(attrs.isDirectory == true && attrs.isSymbolicLink != true, "Invalid overlays directory.")
        let names = try FileManager.default.contentsOfDirectory(atPath: overlays.path)
        let present = Set(names.map { "overlays/" + $0.lowercased() })
        let files = Catalog.base.union(Catalog.audio.intersection(present))
        return try Dictionary(uniqueKeysWithValues: files.map {
            ($0, try read(boot.appendingPathComponent($0), limit: firmwareLimit))
        })
    }

    static func checksums(_ c: Catalog, boot: URL, config: BootDocument, backup: URL? = nil) throws -> [String: String] {
        var sums = ["config.txt": config.original.sha256, "cmdline.txt": config.sibling]
        let hasNVRAM = config.text.range(of: #"(?im)^[ \t]*initramfs nvram\.bin 0x08000000[ \t]*(?:#.*)?$"#,
                                         options: .regularExpression) != nil
        try require(c.nvram == hasNVRAM, "This update needs a different NVRAM layout.")
        if hasNVRAM { _ = try read(boot.appendingPathComponent("nvram.bin"), limit: 2 << 20) }
        let source = c.previousFirmware ?? c.firmware
        let stamp = c.previousFirmware == nil ? c.stamp : c.previousStamp
        let folder = backup?.appendingPathComponent("old/boot") ?? boot
        let original = try inventory(c.previousFirmware == nil ? boot : folder)
        if c.previousFirmware != nil {
            try require(Set(original.keys) == Set(source.keys), "The original firmware layout differs from this update.")
            for (name, hash) in c.firmware { sums["new/boot/" + name] = hash }
        }
        for (name, hash) in source {
            guard let file = original[name] else { throw ManagerError("Missing firmware file.") }
            let actual = file.sha256
            if actual != hash {
                guard name == stubName, let stamp, try normalizedStub(file, stamp: stamp).sha256 == hash else {
                    throw ManagerError("Incompatible firmware file \(name).")
                }
            }
            sums[(c.previousFirmware == nil ? "boot/" : "old/boot/") + name] = actual
        }
        for side in ["old", "new"] {
            let prefix = side + "/" + bundle
            sums[side + "/kernel.img"] = side == "old" ? c.previousKernel : c.kernel
            sums[prefix + exe] = side == "old" ? c.previousDriver : c.driver
            for (leaf, hash) in c.resources { sums[prefix + leaf] = hash }
        }
        return sums
    }

    static func save(_ bytes: Data, name: String, in folder: URL, sums: [String: String]) throws {
        try require(bytes.sha256 == sums[name], "Checksum mismatch for \(name). Nothing was installed.")
        let file = folder.appendingPathComponent(name)
        try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        try bytes.write(to: file, options: .withoutOverwriting)
        try require(try read(file).sha256 == sums[name], "Backup verification failed.")
    }
}

extension PairKit {
    init(recovery folderURL: URL, sums: [String: String], root: UUID, selected: String, copy: Recovery) throws {
        let active = try PairStore.selector("kernel=" + selected)
        try require(active == selected, "Unsupported kernel name.")
        let entries = sums.keys.sorted().map { "\(sums[$0]!)  \($0)" }.joined(separator: "\n")
        let template = try Self.resource("install-pair", hash: Self.installer)
        try require(template.contains("kit=$boot/$folder"), "Unsupported install template.")
        firmwareCount = sums.keys.filter { $0.hasPrefix("new/boot/") }.count
        recovery = folderURL
        folder = "Pectin-" + copy.id.prefix(16)
        // Replace the lookup in the pinned template only. Never interpolate a file path.
        program = template.replacingOccurrences(of: "kit=$boot/$folder", with: "kit=$local_pair")
            .replacingOccurrences(of: "@PART@", with: root.uuidString.lowercased())
            .replacingOccurrences(of: "@FOLDER@", with: folder)
            .replacingOccurrences(of: "@KERNEL@", with: selected)
            .replacingOccurrences(of: "@CHECKSUMS@", with: entries)
        digest = Data(program.utf8).sha256
        before = String(copy.before.prefix(12))
        after = String(copy.after.prefix(12))
    }
}

extension BootService {
    public nonisolated func recoveryFolder(_ volume: Volume) -> URL {
        backups.deletingLastPathComponent().appendingPathComponent("Updates/" + volume.partition.uuidString)
    }

    public func recoveries(_ volume: Volume) throws -> [Recovery] {
        let location = recoveryFolder(volume)
        guard FileManager.default.fileExists(atPath: location.path) else { return [] }
        let names = try FileManager.default.contentsOfDirectory(atPath: location.path)
        return try names.sorted().compactMap { name in
            guard name.range(of: #"^[0-9a-f]{64}\z"#, options: .regularExpression) != nil else { return nil }
            let data = try PairStore.read(location.appendingPathComponent(name + "/manifest.json"), limit: 65536)
            try require(data.sha256 == name, "An update backup changed. Check the Updates folder.")
            return Recovery(name, try Catalog.verified(data))
        }
    }

    public func installedPair(_ volume: Volume) throws -> InstalledPair {
        let boot = try folder(volume)
        let active = try PairStore.selector(load(.config, from: volume).text)
        let files = try PairStore.inventory(boot)
        return try InstalledPair(kernel: PairStore.read(boot.appendingPathComponent(active)).sha256,
                                 driver: PairStore.read(PairStore.driver).sha256,
                                 firmware: files.mapValues(\.sha256), stub: files[PairStore.stubName])
    }

    func recoveryKit(_ volume: Volume, _ copy: Recovery) throws -> PairKit {
        let boot = try folder(volume)
        let path = recoveryFolder(volume).appendingPathComponent(copy.id)
        let data = try PairStore.read(path.appendingPathComponent("manifest.json"), limit: 65536)
        try require(data.sha256 == copy.id, "The update changed. Select it again.")
        let c = try Catalog.verified(data)
        let doc = try load(.config, from: volume)
        return try PairKit(recovery: path, sums: PairStore.checksums(c, boot: boot, config: doc, backup: path), root: volume.root,
                           selected: PairStore.selector(doc.text), copy: copy)
    }

    public func stage(_ update: NetworkUpdate, on volume: Volume,
                      progress: @Sendable (String) async -> Void) async throws -> Recovery {
        let c = try Catalog.verified(update.envelope)
        let boot = try folder(volume)
        let doc = try load(.config, from: volume)
        let active = try PairStore.selector(doc.text)
        let sums = try PairStore.checksums(c, boot: boot, config: doc)
        return try await PairStore.stage(update, at: recoveryFolder(volume), kernel: boot.appendingPathComponent(active),
                                         installed: PairStore.installed, driver: PairStore.driver, sums: sums,
                                         progress: progress) {
            let fresh = try self.load(.config, from: volume)
            let now = try PairStore.checksums(c, boot: boot, config: fresh)
            try require(now == sums, "BOOT changed. Check again.")
        }
    }
}

extension PairStore {
    static func stage(_ update: NetworkUpdate, at parent: URL, kernel: URL, installed: URL, driver: URL,
                      sums: [String: String], progress: @Sendable (String) async -> Void,
                      verify: () async throws -> Void) async throws -> Recovery {
        let c = update.catalog
        let copy = Recovery(update.id, c)
        let manager = FileManager.default
        let final = parent.appendingPathComponent(copy.id)
        if manager.fileExists(atPath: final.path) {
            try require(try read(final.appendingPathComponent("manifest.json"), limit: 65536) == update.envelope,
                        "The saved update descriptor has changed.")
            for (name, hash) in sums where name.hasPrefix("old/") || name.hasPrefix("new/") {
                try require(try read(final.appendingPathComponent(name)).sha256 == hash, "The saved update has changed.")
            }
            try await verify()
            return copy
        }
        try manager.createDirectory(at: parent, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700])
        let temp = parent.appendingPathComponent(".pending-" + UUID().uuidString)
        try manager.createDirectory(at: temp, withIntermediateDirectories: false, attributes: [.posixPermissions: 0o700])
        defer { try? manager.removeItem(at: temp) }
        await progress("Backing up the current kernel and Metal…")
        func save(_ data: Data, _ name: String) throws { try PairStore.save(data, name: name, in: temp, sums: sums) }
        try save(PairStore.read(kernel), "old/kernel.img")
        try save(PairStore.read(driver), "old/" + PairStore.bundle + PairStore.exe)
        for leaf in Catalog.leaves {
            let data = try PairStore.read(installed.appendingPathComponent(leaf), limit: 4 << 20)
            for side in ["old", "new"] { try save(data, side + "/" + PairStore.bundle + leaf) }
        }
        if let previous = c.previousFirmware {
            await progress("Backing up BOOT firmware…")
            for name in previous.keys.sorted() {
                let file = kernel.deletingLastPathComponent().appendingPathComponent(name)
                try save(read(file, limit: firmwareLimit), "old/boot/" + name)
            }
            await progress("Verifying firmware and device trees…")
            for name in c.firmware.keys.sorted() {
                let hash = c.firmware[name]!
                let data = try await Transfer.fetch(update.base.appendingPathComponent(hash), limit: firmwareLimit)
                try save(data, "new/boot/" + name)
            }
        }
        await progress("Downloading and verifying the kernel…")
        try await save(Transfer.fetch(update.base.appendingPathComponent(c.kernel), limit: PairStore.limit), "new/kernel.img")
        await progress("Downloading and verifying Metal…")
        try await save(Transfer.fetch(update.base.appendingPathComponent(c.driver), limit: PairStore.limit),
                       "new/" + PairStore.bundle + PairStore.exe)
        try update.envelope.write(to: temp.appendingPathComponent("manifest.json"), options: .withoutOverwriting)
        try await verify()
        try manager.moveItem(at: temp, to: final)
        return copy
    }
}
