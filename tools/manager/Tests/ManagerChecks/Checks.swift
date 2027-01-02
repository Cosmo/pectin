import Foundation
import PectinCore

private func check(_ ok: Bool, _ message: String) throws {
    if !ok { throw ManagerError("Failed check: " + message) }
}

private func rejects<T>(_ message: String, _ task: () async throws -> T) async throws {
    do { _ = try await task() } catch { return }
    throw ManagerError("Unexpectedly accepted: " + message)
}

@main
struct Checks {
    static func main() async throws {
        let fm = FileManager.default
        let home = fm.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? fm.removeItem(at: home) }
        let folder = home.appendingPathComponent("Test BOOT")
        let copies = home.appendingPathComponent("Backups")
        let service = BootService(simulation: folder, backups: copies)
        let initial = try await service.inspect()
        try check(!initial.mounted, "initial mount status")
        try await rejects("opening an unmounted volume") { try await service.load(.command, from: initial) }
        let v = try await service.toggle(initial)
        try check(v.mounted && v.writable, "mounted")
        try await rejects("stale mount") { try await service.toggle(initial) }
        let wrong = Volume(device: v.device, root: v.root, partition: UUID(), volume: v.volume,
                           path: folder, writable: true)
        try await rejects("changed partition") { try await service.load(.config, from: wrong) }
        if let template = CommandLine.arguments.dropFirst().first {
            let dir = URL(fileURLWithPath: template, isDirectory: true)
            for file in BootFile.allCases {
                let input = try String(contentsOf: dir.appendingPathComponent(file.rawValue), encoding: .utf8)
                let bytes = Data(input.replacingOccurrences(of: "{root_uuid}", with: v.root.uuidString).utf8)
                try BootRules.validate(file, data: bytes, root: v.root, previous: bytes)
            }
            print("Checkout BOOT templates passed.")
        }
        let report = "disk1s2\n\(v.root)\n\(v.partition)\n\(v.volume)\ntrue\n"
        try check(try !Volume(report: report).mounted, "empty mount point")
        try check(try Volume(report: report + "/Volumes/BOOT 1").writable, "mount with space")
        for bad in ["../BOOT", "/Volumes/..", "/Volumes/BOOT/child", "/Volumes/BOOT\nx"] {
            try await rejects("invalid mount point") { try Volume(report: report + bad) }
        }
        let config = folder.appendingPathComponent("config.txt")
        let command = folder.appendingPathComponent("cmdline.txt")
        let document = try await service.load(.config, from: v)
        let cmd = try await service.load(.command, from: v)
        for bad in ["include alt.txt", "cmdline=alt.txt", "kernel=pk0000000000000000.img",
                    "initramfs extra", "armstub=test.bin", "ramfsfile=abc", "\0"] {
            try check(document.validationError(document.text + bad) != nil, bad)
        }
        try check(document.validationError(document.text.replacingOccurrences(of: "0x80000", with: "0x100000")) != nil,
                  "kernel address")
        try check(document.validationError(document.text + String(repeating: "a", count: 65536)) != nil, "file limit")
        try check(document.validationError(document.text.replacingOccurrences(of: "[all]", with: "[none]")) != nil,
                  "conditional kernel")
        try check(cmd.validationError(cmd.text.lowercased()) != nil, "case-sensitive root selector")
        for bad in ["root=PARTUUID=\(UUID())", cmd.text + "quiet", "rd=disk8 " + cmd.text,
                    "-amfi_get_out_of_my_way=1 " + cmd.text, "root=disk2 " + cmd.text,
                    String(repeating: "a", count: 1024) + " " + cmd.text] {
            try check(cmd.validationError(bad) != nil, "unsafe command line")
        }
        let crlf = Data(document.text.replacingOccurrences(of: "\n", with: "\r\n").utf8)
        try crlf.write(to: config)
        try await rejects("concurrent edit") { try await service.save(document, text: document.text + "# edit") }
        try await rejects("concurrent sibling edit") { try await service.save(cmd, text: "-v " + cmd.text) }
        let current = try await service.load(.config, from: v)
        let saved = try await service.save(current, text: current.text + "# edited\n")
        try check(try Data(contentsOf: config) == crlf + Data("# edited\r\n".utf8), "line endings")
        _ = try await service.save(saved, text: saved.text)
        let files = try fm.contentsOfDirectory(at: copies.appendingPathComponent(v.partition.uuidString),
                                               includingPropertiesForKeys: nil)
        try check(files.count == 1, "exactly one backup")
        try check(try Data(contentsOf: files[0]) == crlf, "backup matches original")
        let updated = try await service.load(.command, from: v)
        _ = try await service.save(updated, text: "-v " + updated.text)
        try check(try String(contentsOf: command, encoding: .utf8) == "-v " + cmd.text, "command line save")
        try fm.removeItem(at: config)
        try fm.createSymbolicLink(at: config, withDestinationURL: files[0])
        try await rejects("symlink") { try await service.load(.config, from: v) }
        let closed = try await service.toggle(v)
        try check(!closed.mounted, "unmount")
        #if arch(x86_64)
        try await rejects("native Intel access") { try await BootService(simulation: nil, backups: copies).inspect() }
        #endif
        print("BOOT discovery, validation, conflict and backup checks passed.")
    }
}
