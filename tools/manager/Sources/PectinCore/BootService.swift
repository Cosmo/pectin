import Foundation

public actor BootService {
    private let mock: URL?
    private var mounted = false
    public nonisolated let backups: URL
    private let mockRoot = UUID(uuidString: "AD5EFE04-C1EA-40BA-B102-D5D1269BC54A")!
    private let mockPartition = UUID(uuidString: "3B8E85DF-5D66-4A55-B913-317371328768")!
    private let mockVolume = UUID(uuidString: "1A30B218-F01A-4D2A-B87B-97EA5BA0AA4D")!

    public init(simulation: URL?, backups: URL) {
        self.mock = simulation
        self.backups = backups
    }

    public func inspect() throws -> Volume {
        if let mock {
            return Volume(device: "Simulated disk", root: mockRoot, partition: mockPartition, volume: mockVolume,
                          path: mounted ? mock : nil, writable: mounted)
        }
        return try NativeBoot.inspect()
    }

    private func confirm(_ expected: Volume) throws {
        try require(try inspect() == expected, "BOOT changed. Refresh before continuing.")
    }

    public func toggle(_ volume: Volume) throws -> Volume {
        try confirm(volume)
        if let mock {
            if !mounted {
                let manager = FileManager.default
                try manager.createDirectory(at: mock, withIntermediateDirectories: true)
                try require(try mock.resourceValues(forKeys: [.isSymbolicLinkKey]).isSymbolicLink != true,
                            "Unexpected simulation folder.")
                let files: [BootFile: String] = [
                    .config: "# Pectin | Simulated BOOT\n[all]\ndtparam=i2c_arm=on\ndtparam=spi=on\n\nkernel=kernel_2712.img\nkernel_address=0x80000\ninitramfs nvram.bin 0x08000000\n",
                    .command: "console=serial0,115200 quiet root=PARTUUID=\(mockRoot.uuidString) modules-load=snd-dummy\n"
                ]
                for (name, value) in files {
                    let path = mock.appendingPathComponent(name.rawValue)
                    if !manager.fileExists(atPath: path.path) {
                        try Data(value.utf8).write(to: path, options: .withoutOverwriting)
                    }
                }
            }
            mounted.toggle()
        } else {
            try NativeBoot.change(volume.mounted ? "unmount" : "mount", volume)
        }
        let after = try inspect()
        try require(volume.identity == after.identity && volume.mounted != after.mounted,
                    "Could not confirm the new BOOT state. Refresh and try again.")
        return after
    }

    public func folder(_ volume: Volume) throws -> URL {
        try confirm(volume)
        guard let path = volume.path else { throw ManagerError("Mount BOOT first.") }
        return path
    }

    private func read(_ file: BootFile, at directory: URL, backup: String? = nil) throws -> Data {
        let url = directory.appendingPathComponent(backup ?? file.rawValue)
        let fd = open(url.path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)
        guard fd >= 0 else { throw ManagerError("Cannot open \(file.rawValue) on BOOT.") }
        let handle = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
        defer { try? handle.close() }
        var status = stat()
        try require(fstat(fd, &status) == 0 && status.st_mode & S_IFMT == S_IFREG &&
                    status.st_size > 0 && status.st_size <= file.limit, "Unexpected \(file.rawValue) on BOOT.")
        let bytes = try handle.read(upToCount: file.limit + 1) ?? Data()
        try require(bytes.count == status.st_size, "Incomplete BOOT read.")
        return bytes
    }

    public func load(_ file: BootFile, from volume: Volume) throws -> BootDocument {
        let path = try folder(volume)
        let config = try read(.config, at: path)
        let command = try read(.command, at: path)
        try BootRules.validate(.config, data: config, root: volume.root, previous: config)
        try BootRules.validate(.command, data: command, root: volume.root, previous: command)
        return try BootDocument(file, original: file == .config ? config : command,
                                sibling: file == .config ? command : config, volume: volume)
    }

    public func previewBackup(_ url: URL, on volume: Volume) throws -> (BootDocument, String) {
        let directory = backups.appendingPathComponent(volume.partition.uuidString)
        let name = url.lastPathComponent
        guard url.standardizedFileURL == directory.appendingPathComponent(name).standardizedFileURL,
              let file = BootFile.allCases.first(where: { name.hasSuffix("-" + $0.rawValue) }) else {
            throw ManagerError("Choose a backup for this BOOT partition.")
        }
        let current = try load(file, from: volume)
        let copy = try read(file, at: directory, backup: name)
        try BootRules.validate(file, data: copy, root: volume.root, previous: current.original)
        return (current, String(decoding: copy, as: UTF8.self).replacingOccurrences(of: "\r\n", with: "\n"))
    }

    public func save(_ document: BootDocument, text: String) throws -> BootDocument {
        let volume = document.volume
        guard let path = volume.path, volume.writable else { throw ManagerError("BOOT is read-only.") }
        let fresh = try load(document.file, from: volume)
        try require(fresh.original == document.original && fresh.sibling == document.sibling,
                    "BOOT settings changed elsewhere. Reload before saving.")
        let new = document.encode(text)
        try BootRules.validate(document.file, data: new, root: volume.root, previous: document.original)
        if new == document.original { return fresh }

        let directory = backups.appendingPathComponent(volume.partition.uuidString)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true,
                                                attributes: [.posixPermissions: 0o700])
        let stamp = ISO8601DateFormatter().string(from: Date()).replacingOccurrences(of: ":", with: "-")
        let name = "\(stamp)-\(UUID().uuidString.prefix(8))-\(document.file.rawValue)"
        let backup = directory.appendingPathComponent(name)
        try privateCopy(document.original, to: backup)
        try require(try Data(contentsOf: backup) == document.original, "Could not verify the backup.")

        if mock != nil {
            try new.write(to: path.appendingPathComponent(document.file.rawValue), options: .atomic)
        } else {
            let id = UUID().uuidString
            let input = URL(fileURLWithPath: "/private/tmp/pectin-manager-" + id)
            try privateCopy(new, to: input)
            defer { try? FileManager.default.removeItem(at: input) }
            try NativeBoot.change("save", volume, extra: [document.file.rawValue, id,
                                                         document.original.sha256, document.sibling, new.sha256])
        }
        let verified = try load(document.file, from: volume)
        try require(verified.original == new && verified.sibling == document.sibling,
                    "Could not verify BOOT after saving. Check the backup before restarting.")
        return verified
    }

    private func privateCopy(_ data: Data, to url: URL) throws {
        let fd = open(url.path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0o600)
        guard fd >= 0 else { throw ManagerError("Could not create a private copy. BOOT was not changed.") }
        let handle = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
        do {
            try handle.write(contentsOf: data)
            try handle.synchronize()
            try handle.close()
        } catch {
            try? handle.close()
            try? FileManager.default.removeItem(at: url)
            throw error
        }
    }
}
