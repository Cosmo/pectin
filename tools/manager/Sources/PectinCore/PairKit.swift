import Foundation

public enum PairOperation: String, Sendable { case check, install, restore }
public enum PairState: String, Sendable { case old, new, mixed }

public struct PairReview: Equatable, Sendable {
    public let volume: Volume
    public let digest: String
    public let state: PairState
    public let before, after: String
    public var firmwareCount: Int = 0
    public var code: String {
        let chars = Array(digest.prefix(24).uppercased())
        return stride(from: 0, to: chars.count, by: 4).map { String(chars[$0..<$0 + 4]) }.joined(separator: " ")
    }
    public var operation: PairOperation { state == .old ? .install : .restore }
}

// BOOT is writable. Treat both scripts as untrusted data, including after authorization.
// Only render the template from the app, with validated values from the Imager manifest.
struct PairKit {
    let program, digest, folder, before, after: String
    let recovery: URL?
    let firmwareCount: Int
    static let launcher = "b52c972a39147894731fb3162145d43d48608482d9d427f110de17eed128a031"
    static let installer = "2b7cbd7bf5521c9502a4ef9cc6610d15b60a5194d209c5358329f15072c71e68"
    static let legacy = "15d2627b822865382d07c2abf06225121c3955068765b3fba6c4b144bc0fc1cb"
    static let previous = "20d0c4da3cfe35a012c34fe8badf196f62bb4c4b1723995d5eb4f04fb54234bd"

    static func text(_ url: URL) throws -> String {
        let fd = open(url.path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW)
        guard fd >= 0 else { throw ManagerError("Missing update files. Stage the package in Pectin Imager.") }
        let handle = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
        defer { try? handle.close() }
        var st = stat()
        guard fstat(fd, &st) == 0, st.st_mode & S_IFMT == S_IFREG, (1...65536).contains(st.st_size),
              let bytes = try handle.read(upToCount: 65537), bytes.count == st.st_size,
              bytes.allSatisfy({ $0 == 10 || (32...126).contains($0) }) else {
            throw ManagerError("Invalid update metadata.")
        }
        return String(decoding: bytes, as: UTF8.self)
    }

    static func resource(_ name: String, hash: String) throws -> String {
        guard let url = Bundle.main.url(forResource: name, withExtension: "sh") else {
            throw ManagerError("Open the packaged Pectin Manager app.")
        }
        let data = try text(url)
        try require(Data(data.utf8).sha256 == hash, "The bundled update tool has changed.")
        return data
    }

    static func match(_ pattern: String, in input: String) throws -> [String] {
        let regex = try NSRegularExpression(pattern: pattern)
        guard let m = regex.firstMatch(in: input, range: NSRange(input.startIndex..., in: input)) else {
            throw ManagerError("Unrecognized update. Stage it again in Pectin Imager.")
        }
        return (1..<m.numberOfRanges).map { (input as NSString).substring(with: m.range(at: $0)) }
    }

    init(directory: URL, root: UUID, selected: String) throws {
        recovery = nil
        let entry = try Self.text(directory.appendingPathComponent("update.sh"))
        let head = try Self.match(#"\nfolder='(Pectin-[0-9a-f]{16})'\nexpected='([a-f0-9]{64})'\n"#, in: entry)
        folder = head[0]
        digest = head[1]
        let launcher = try Self.resource("launch-pair", hash: Self.launcher)
        try require(entry == launcher.replacingOccurrences(of: "@FOLDER@", with: folder)
            .replacingOccurrences(of: "@SHA256@", with: digest), "Unexpected BOOT launcher.")
        let kit = directory.appendingPathComponent(folder)
        let kind = try kit.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
        try require(kind.isDirectory == true && kind.isSymbolicLink != true, "Invalid staged directory.")
        let script = try Self.text(kit.appendingPathComponent("update.sh"))
        try require(Data(script.utf8).sha256 == digest, "Staged installer checksum mismatch.")
        let fields = try Self.match(#"\npart='([0-9a-f-]{36})'\nactive='(kernel_2712\.img|pk[0-9a-f]{16}\.img)'\nfolder='(Pectin-[0-9a-f]{16})'\nchecksums=\$\(cat <<'SUMS'\n([^\r]+?)\nSUMS\n\)"#, in: script)
        try require(fields[0] == root.uuidString.lowercased() && fields[2] == folder &&
                    fields[1] == selected, "This update belongs to another installation or kernel.")
        let entries = fields[3].components(separatedBy: "\n")
        var sums: [String: String] = [:]
        var required: Set<String> = ["config.txt", "cmdline.txt"]
        var source = Set<String>(), target = Set<String>(), fixed = Set<String>()
        for side in ["old", "new"] {
            required.insert(side + "/kernel.img")
            for leaf in ["Info.plist", "MacOS/PectinMetal", "Resources/THIRD_PARTY_NOTICES.txt",
                         "_CodeSignature/CodeResources"] {
                required.insert(side + "/PectinMetal.bundle/Contents/" + leaf)
            }
        }
        for line in entries {
            let item = try Self.match(#"^([a-f0-9]{64})  ([A-Za-z0-9._/-]{1,160})$"#, in: line)
            let name = item[1]
            try require(sums[name] == nil, "Duplicate manifest entry.")
            if name.hasPrefix("old/boot/") { source.insert(String(name.dropFirst(9))) }
            else if name.hasPrefix("new/boot/") { target.insert(String(name.dropFirst(9))) }
            else if name.hasPrefix("boot/") { fixed.insert(String(name.dropFirst(5))) }
            else { try require(required.contains(name), "Unexpected manifest entry.") }
            sums[name] = item[0]
        }
        try require(required.isSubset(of: Set(sums.keys)), "The update is incomplete.")
        firmwareCount = target.count
        if target.isEmpty {
            try require(source.isEmpty && Catalog.base.isSubset(of: fixed) && fixed.isSubset(of: Catalog.managed),
                        "Unexpected BOOT requirements.")
        } else {
            try require(fixed.isEmpty && Catalog.validFirmware(source: source, target: target),
                        "Unexpected BOOT firmware layout.")
        }
        let placeholders = ["@PART@", "@KERNEL@", "@FOLDER@", "@CHECKSUMS@"]
        var layout = script
        var trusted = try Self.resource("install-pair", hash: Self.installer)
        for (value, placeholder) in zip(fields, placeholders) {
            layout = layout.replacingOccurrences(of: value, with: placeholder)
            trusted = trusted.replacingOccurrences(of: placeholder, with: value)
        }
        let legacy = target.isEmpty && [Self.previous, Self.legacy].contains(Data(layout.utf8).sha256)
        try require(script == trusted || legacy,
                    "Unsupported installer version. Stage the pair again.")
        program = trusted
        before = String(sums["old/kernel.img"]!.prefix(12))
        after = String(sums["new/kernel.img"]!.prefix(12))
    }
}

extension BootService {
    func kit(_ volume: Volume) throws -> PairKit {
        let folder = try folder(volume)
        let config = try load(.config, from: volume)
        let kernel = try PairKit.match(#"(?im)^[ \t]*kernel[ \t]*=[ \t]*(kernel_2712\.img|pk[0-9a-f]{16}\.img)[ \t]*(?:#.*)?$"#,
                                       in: config.text)[0]
        return try PairKit(directory: folder, root: volume.root, selected: kernel)
    }

    func package(_ volume: Volume, _ copy: Recovery?) throws -> PairKit {
        if let copy { return try recoveryKit(volume, copy) }
        return try kit(volume)
    }

    public func checkPair(_ volume: Volume, recovery: Recovery? = nil) throws -> PairReview {
        let package = try package(volume, recovery)
        let result = try NativeBoot.pair(.check, volume: volume, kit: package)
        let state = try PairKit.match(#"(?m)^PECTIN_STATE=(old|new|mixed)$"#, in: result)
        guard let current = PairState(rawValue: state[0]) else { throw ManagerError("Unknown installed pair.") }
        return PairReview(volume: volume, digest: package.digest, state: current,
                          before: package.before, after: package.after, firmwareCount: package.firmwareCount)
    }

    public func applyPair(_ approved: PairReview, recovery: Recovery? = nil) throws -> Volume {
        let fresh = try checkPair(approved.volume, recovery: recovery)
        try require(fresh == approved, "The installed pair changed. Check the update again.")
        let package = try package(approved.volume, recovery)
        try require(package.digest == approved.digest, "The update changed. Check it again.")
        _ = try NativeBoot.pair(approved.operation, volume: approved.volume, kit: package)
        let result = try inspect()
        try require(result.identity == approved.volume.identity && !result.mounted,
                    "Check BOOT before restarting. Could not confirm unmount.")
        return result
    }
}
