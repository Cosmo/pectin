// This executable only parses metadata. Tests/Bridge.sh runs the result with isolated paths and fake disks.
import Foundation
import CryptoKit

@main
struct PairChecks {
    static func main() async throws {
        let directory = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)
        let root = UUID(uuidString: CommandLine.arguments[2])!
        func open(_ system: UUID) throws -> PairKit {
            try PairKit(directory: directory, root: system, selected: "kernel_2712.img")
        }
        try await network(directory, root)
        let kit = try open(root)
        precondition((try? open(UUID())) == nil)
        let url = directory.appendingPathComponent(kit.folder + "/update.sh")
        let original = try Data(contentsOf: url)
        try (original + Data("unexpected\n".utf8)).write(to: url)
        precondition((try? open(root)) == nil)
        try original.write(to: url)
        let entry = directory.appendingPathComponent("update.sh")
        let launcher = try Data(contentsOf: entry)
        try (launcher + Data("unexpected\n".utf8)).write(to: entry)
        precondition((try? open(root)) == nil)
        try launcher.write(to: entry)
        let rendered = try open(root)
        precondition(rendered.program == kit.program)
        try rendered.program.write(to: directory.deletingLastPathComponent().appendingPathComponent("pair.sh"),
                                   atomically: true, encoding: .utf8)
    }
}
