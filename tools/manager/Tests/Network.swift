import Foundation
import CryptoKit

extension PairChecks {
    static func network(_ boot: URL, _ root: UUID) async throws {
        func release(_ version: String, draft: Bool = false) -> [String: Any] {
            let zip = "PectinManager-\(version)-arm64.zip"
            return ["tag_name": "manager-v" + version, "draft": draft, "prerelease": false,
                    "assets": [["name": zip], ["name": zip + ".sha256"]]]
        }
        let list = try JSONSerialization.data(withJSONObject: [release("0.9.0"), release("0.10.0"),
                                                                  release("1.0.0", draft: true), release("2.0.0-beta")])
        let app = try ManagerRelease.parse(list)
        precondition(app.version == "0.10.0" && app.isNewer(than: "0.9.0") && !app.isNewer(than: "1.0.0"))
        for invalid in ["file:///tmp", "http://example.com", "https://user@host", "http://172.32.1.2", "https://x/?key=value"] {
            precondition((try? NetworkUpdate.endpoint(invalid)) == nil)
        }
        let lab = boot.deletingLastPathComponent()
        let server = try NetworkUpdate.endpoint(CommandLine.arguments[3])
        let feed = lab.appendingPathComponent("feed")
        let installed = lab.appendingPathComponent("installed/Contents")
        let active = boot.appendingPathComponent("kernel_2712.img")
        let oldDriver = lab.appendingPathComponent("driver")
        let newDriver = try Data(contentsOf: lab.appendingPathComponent("new/" + PairStore.bundle + PairStore.exe))
        let newKernel = Data("new kernel".utf8)
        func hashes(_ base: URL, _ names: [String]) throws -> [String: String] {
            try Dictionary(uniqueKeysWithValues: names.map { ($0, try PairStore.read(base.appendingPathComponent($0)).sha256) })
        }
        let saved = try Data(contentsOf: boot.appendingPathComponent("config.txt"))
        let command = try Data(contentsOf: boot.appendingPathComponent("cmdline.txt"))
        let volume = Volume(device: "disk9s2", root: root, partition: UUID(), volume: UUID(), path: boot, writable: true)
        let config = try BootDocument(.config, original: saved, sibling: command, volume: volume)
        let stamp = "21:15:46, Jan  1 2027"
        let trial = try PairStore.normalizedStub(Data("Built : 21:15:49, Jan  1 2027\0".utf8), stamp: stamp)
        precondition(trial == Data("Built : \(stamp)\0".utf8))
        let nvram = config.text.contains("initramfs nvram.bin")
        if nvram { try Data([1]).write(to: boot.appendingPathComponent("nvram.bin")) }
        let fixture = try Catalog(format: "Pectin-OTA-1", version: "test1", build: "26B131",
                                  previousKernel: PairStore.read(active).sha256, previousDriver: PairStore.read(oldDriver).sha256,
                                  kernel: newKernel.sha256, driver: newDriver.sha256, stamp: stamp, nvram: nvram,
                                  resources: hashes(installed, Catalog.leaves), firmware: hashes(boot, Catalog.firmwareFiles))
        let key = Curve25519.Signing.PrivateKey()
        let payload = try JSONEncoder().encode(fixture)
        let signature = try key.signature(for: payload)
        let envelope = try JSONEncoder().encode(["payload": payload, "signature": signature])
        let pub = key.publicKey.rawRepresentation.base64EncodedString()
        precondition((try? Catalog.verified(envelope)) == nil)
        let bad = try JSONEncoder().encode(["payload": payload + Data([32]), "signature": signature])
        precondition((try? Catalog.verified(bad, publicKey: pub)) == nil)
        try envelope.write(to: feed.appendingPathComponent("manifest.json"))
        let response = try await Transfer.fetch(server.appendingPathComponent("manifest.json"), limit: 65536)
        let c = try Catalog.verified(response, publicKey: pub)
        let update = NetworkUpdate(catalog: c, envelope: response, base: server)
        precondition(InstalledPair(kernel: c.previousKernel, driver: c.previousDriver).state(for: update) == .old)
        precondition(InstalledPair(kernel: c.kernel, driver: c.previousDriver).state(for: update) == .mixed)
        precondition(InstalledPair(kernel: c.kernel, driver: c.driver).state(for: update) == .new)
        let sums = try PairStore.checksums(c, boot: boot, config: config)
        let target = lab.appendingPathComponent("Local backup's folder")
        let blob = feed.appendingPathComponent(c.kernel)
        try Data("changed".utf8).write(to: blob)
        try newDriver.write(to: feed.appendingPathComponent(c.driver))
        func stage() async throws -> Recovery {
            try await PairStore.stage(update, at: target, kernel: active, installed: installed, driver: oldDriver,
                                      sums: sums, progress: { _ in }, verify: {})
        }
        do { _ = try await Transfer.fetch(server.appendingPathComponent(c.kernel), limit: 2); preconditionFailure() }
        catch { precondition(error is ManagerError) }
        do { _ = try await stage(); preconditionFailure() }
        catch { precondition(error.localizedDescription.contains("Checksum mismatch")) }
        let pending = try FileManager.default.contentsOfDirectory(atPath: target.path)
        precondition(pending.isEmpty)
        try newKernel.write(to: blob)
        let copy = try await stage()
        let path = target.appendingPathComponent(copy.id)
        _ = try PairKit(recovery: path, sums: sums, root: root, selected: "kernel_2712.img", copy: copy)
        var source = fixture.firmware
        source[PairStore.stubName] = trial.sha256
        var files: [String: String] = [:]
        for name in Catalog.managed {
            let bytes = Data(("target-" + name).utf8)
            try bytes.write(to: feed.appendingPathComponent(bytes.sha256))
            files[name] = bytes.sha256
        }
        let next = Catalog(format: "Pectin-OTA-2", version: "test2", build: "26B131",
                           previousKernel: c.previousKernel, previousDriver: c.previousDriver,
                           kernel: c.kernel, driver: c.driver, stamp: stamp, nvram: nvram,
                           resources: c.resources, firmware: files, previousFirmware: source, previousStamp: stamp)
        let body = try JSONEncoder().encode(next)
        let signed = try JSONEncoder().encode(["payload": body, "signature": key.signature(for: body)])
        let verified = try Catalog.verified(signed, publicKey: pub)
        let upgrade = NetworkUpdate(catalog: verified, envelope: signed, base: server)
        let snapshot = try PairStore.inventory(boot)
        let installedVersion = InstalledPair(kernel: c.previousKernel, driver: c.previousDriver,
                                              firmware: snapshot.mapValues(\.sha256), stub: snapshot[PairStore.stubName])
        precondition(installedVersion.state(for: upgrade) == .old)
        precondition(InstalledPair(kernel: c.kernel, driver: c.driver, firmware: source).state(for: upgrade) == .mixed)
        precondition(InstalledPair(kernel: c.kernel, driver: c.driver, firmware: files).state(for: upgrade) == .new)
        let expected = try PairStore.checksums(verified, boot: boot, config: config)
        func stageFirmware() async throws -> Recovery {
            try await PairStore.stage(upgrade, at: target, kernel: active, installed: installed, driver: oldDriver,
                                      sums: expected, progress: { _ in }, verify: {})
        }
        let stub = feed.appendingPathComponent(files[PairStore.stubName]!)
        let good = try Data(contentsOf: stub)
        try Data("damaged".utf8).write(to: stub)
        do { _ = try await stageFirmware(); preconditionFailure() }
        catch { precondition(error.localizedDescription.contains("Checksum mismatch")) }
        try good.write(to: stub)
        let backup = try await stageFirmware()
        let folder = target.appendingPathComponent(backup.id)
        let offline = try PairStore.checksums(verified, boot: boot, config: config, backup: folder)
        precondition(offline == expected)
        let kit = try PairKit(recovery: folder, sums: offline, root: root, selected: "kernel_2712.img", copy: backup)
        precondition(kit.firmwareCount == 13)
        try kit.program.write(to: lab.appendingPathComponent("ota.sh"), atomically: true, encoding: .utf8)
        try folder.path.write(to: lab.appendingPathComponent("ota-path"), atomically: true, encoding: .utf8)
        print("Release sorting, trust, network limits, tampering, backup and OTA staging passed.")
    }
}
