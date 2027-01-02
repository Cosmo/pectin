import CryptoKit
import Foundation

public struct ManagerError: LocalizedError {
    public let errorDescription: String?
    public init(_ message: String) { errorDescription = message }
}

func require(_ condition: Bool, _ message: String) throws {
    if !condition { throw ManagerError(message) }
}

public enum BootFile: String, CaseIterable, Identifiable, Sendable {
    case config = "config.txt"
    case command = "cmdline.txt"
    public var id: String { rawValue }
    var limit: Int { self == .config ? 65536 : 1024 }
}

extension Data {
    var sha256: String { SHA256.hash(data: self).map { String(format: "%02x", $0) }.joined() }
}

public struct BootDocument: Sendable {
    public let file: BootFile
    public let text: String
    let original: Data
    let sibling: String
    let volume: Volume

    init(_ file: BootFile, original: Data, sibling: Data, volume: Volume) throws {
        guard let value = String(data: original, encoding: .utf8), !value.contains("\0") else {
            throw ManagerError("Expected UTF-8 text in \(file.rawValue).")
        }
        self.file = file
        self.original = original
        self.sibling = sibling.sha256
        self.volume = volume
        text = value.replacingOccurrences(of: "\r\n", with: "\n")
    }

    func encode(_ edit: String) -> Data {
        let normalized = edit.replacingOccurrences(of: "\r\n", with: "\n")
        let crlf = original.range(of: Data([13, 10])) != nil
        return Data((crlf ? normalized.replacingOccurrences(of: "\n", with: "\r\n") : normalized).utf8)
    }

    public func validationError(_ edit: String) -> String? {
        do {
            try BootRules.validate(file, data: encode(edit), root: volume.root, previous: original)
            return nil
        } catch { return error.localizedDescription }
    }
}

// Keep the same kernel, NVRAM and system volume protections as Imager's BOOT transaction.
public enum BootRules {
    public static func validate(_ file: BootFile, data: Data, root: UUID, previous: Data) throws {
        guard !data.isEmpty, data.count <= file.limit, let text = String(data: data, encoding: .utf8),
              !text.unicodeScalars.contains(where: { $0.value < 32 && ![9, 10, 13].contains($0.value) }) else {
            throw ManagerError("Use UTF-8 text, up to \(file.limit) bytes.")
        }
        let clean = text.replacingOccurrences(of: "\r\n", with: "\n")
        try require(!clean.contains("\r"), "Use standard line endings.")
        if file == .command {
            let line = clean.hasSuffix("\n") ? String(clean.dropLast()) : clean
            try require(!line.contains("\n"), "Keep the command line on a single line.")
            let words = line.split(whereSeparator: { $0.isWhitespace })
            let roots = words.filter { $0.lowercased().hasPrefix("root=") || $0.lowercased().hasPrefix("rd=") }
            try require(roots.count == 1 && roots[0].hasPrefix("root=PARTUUID=") &&
                        roots[0].dropFirst("root=PARTUUID=".count).uppercased() == root.uuidString,
                        "Keep the original root PARTUUID.")
            for word in words {
                let key = word.lowercased().drop(while: { $0 == "-" }).prefix(while: { $0 != "=" })
                try require(key != "amfi" && !key.hasPrefix("amfi_"), "Keep signature enforcement enabled.")
            }
        } else {
            let initial = try selectors(String(decoding: previous, as: UTF8.self))
            let edited = try selectors(clean)
            try require(initial == edited, "Keep the current kernel, load address and NVRAM settings.")
        }
    }

    private static func selectors(_ text: String) throws -> [String] {
        var entries = [String]()
        var activeForAll = true
        for raw in text.components(separatedBy: .newlines) {
            let line = String(raw.prefix { $0 != "#" }).trimmingCharacters(in: .whitespaces).lowercased()
            let key = String(line.prefix { $0 != "=" && !$0.isWhitespace })
            if ["include", "cmdline", "os_prefix", "armstub", "kernel_old", "auto_initramfs", "ramfsfile",
                "ramfsaddr"].contains(key) {
                throw ManagerError("Unsupported boot override: \(key).")
            }
            if line.hasPrefix("[") { activeForAll = line == "[all]" }
            if ["kernel", "kernel_address", "initramfs"].contains(key) {
                try require(activeForAll, "Keep the Pectin boot settings under [all].")
                entries.append(line)
            }
        }
        let kernels = entries.filter { $0.hasPrefix("kernel") && !$0.hasPrefix("kernel_address") }
        let address = entries.filter { $0.hasPrefix("kernel_address") }
        let nvram = entries.filter { $0.hasPrefix("initramfs") }
        try require(kernels.count == 1 &&
                    kernels[0].range(of: #"^kernel\s*=\s*(kernel_2712\.img|pk[0-9a-f]{16}\.img)$"#,
                                     options: .regularExpression) != nil &&
                    address == ["kernel_address=0x80000"] &&
                    (nvram.isEmpty || nvram == ["initramfs nvram.bin 0x08000000"]),
                    "Expected one Pectin kernel and the standard BOOT layout.")
        return entries
    }
}
