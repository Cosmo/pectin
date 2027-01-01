import XCTest
@testable import PectinSetup

final class PreparationTests: XCTestCase {
    let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
    override func setUpWithError() throws {
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: false)
    }
    override func tearDownWithError() throws { try FileManager.default.removeItem(at: dir) }

    func testInteractiveChildSharesProcessGroup() throws {
        try Command.run("/bin/sh", ["-c", #"""
            test "$(/bin/ps -o pgid= -p $$)" = "$(/bin/ps -o pgid= -p $PPID)" && test "$1" = "a b"
            """#, "probe", "a b"])
        XCTAssertThrowsError(try Command.run("/bin/sh", ["-c", "exit 7"])) { error in
            XCTAssertTrue(error.localizedDescription.contains("exit 7"))
        }
        XCTAssertThrowsError(try Command.run("/does/not/exist", []))
    }

    func testReleaseSelection() throws {
        XCTAssertEqual(try Catalog.resolve("26B131").version, "27.2.1")
        XCTAssertThrowsError(try Catalog.resolve("26B123"))
        XCTAssertEqual(Set(Catalog.releases.map(\.build)).count, Catalog.releases.count)
    }

    func testReuseAndPreserveLocalMedia() throws {
        let file = dir.appendingPathComponent("test.ipsw")
        let release = Release(version: "1", build: "Test", url: file, downloadBytes: 3,
                              archiveHash: "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
        for string in ["bad", "ab", "abcd"] {
            try Data(string.utf8).write(to: file)
            XCTAssertThrowsError(try release.download(to: dir))
            XCTAssertEqual(try Data(contentsOf: file), Data(string.utf8))
        }
        try Data("abc".utf8).write(to: file)
        XCTAssertEqual(try release.download(to: dir), file)
    }

    func testAPFSProtection() throws {
        let root = ["APFSPhysicalStores": [["APFSPhysicalStore": "disk0s2"], ["APFSPhysicalStore": "disk12s4"]]]
        let physical: Set = ["disk0", "disk12"]
        XCTAssertEqual(try Drive.backing(root, physical: physical), ["disk0", "disk12"])
        XCTAssertThrowsError(try Drive.backing(["APFSPhysicalStores": [["APFSPhysicalStore": "disk0"]]], physical: physical))
        XCTAssertNil(try Drive.backing([:], physical: physical))
    }

    func testProtectsOtherFormatsAndRefusesDiskImages() {
        let exfat: Report = ["DeviceIdentifier": "disk5s1", "ParentWholeDisk": "disk5", "FilesystemType": "exfat"]
        let apfs: Report = ["ParentWholeDisk": "disk9", "APFSPhysicalStores": [["APFSPhysicalStore": "disk5s2"]]]
        for volume in [exfat, apfs] {
            XCTAssertEqual(try Drive.backing(volume, physical: ["disk0", "disk5"]), ["disk5"])
            XCTAssertNil(try Drive.backing(volume, physical: ["disk0"]))
        }
    }

    func testBuiltInReaderRequiresRemovableSDMedia() {
        let card: Report = ["DeviceIdentifier": "disk6", "WholeDisk": true, "Internal": true,
                            "WritableMedia": true, "TotalSize": Int64(495_229_861_888),
                            "VirtualOrPhysical": "Physical", "DeviceBlockSize": 512,
                            "BusProtocol": "Secure Digital", "OSInternalMedia": false,
                            "Ejectable": true, "RemovableMedia": true]
        XCTAssertTrue(Drive.allowed(card, name: "disk6", excluding: []))
        XCTAssertFalse(Drive.allowed(card, name: "disk6", excluding: ["disk6"]))
        let invalid: Report = ["BusProtocol": "PCI-Express", "Ejectable": false, "RemovableMedia": false,
                               "OSInternalMedia": true, "WritableMedia": false, "DeviceBlockSize": 4096]
        for (key, value) in invalid {
            var changed = card
            changed[key] = value
            XCTAssertFalse(Drive.allowed(changed, name: "disk6", excluding: []), key)
            changed[key] = nil
            XCTAssertFalse(Drive.allowed(changed, name: "disk6", excluding: []), key)
        }
    }

    func testExternalDrive() {
        let disk: Report = ["DeviceIdentifier": "disk7", "WholeDisk": true, "Internal": false,
                            "WritableMedia": true, "TotalSize": Drive.minimumBytes(intelApps: false),
                            "VirtualOrPhysical": "Physical", "DeviceBlockSize": 512]
        XCTAssertTrue(Drive.allowed(disk, name: "disk7", excluding: []))
        XCTAssertFalse(Drive.allowed(disk, name: "disk7", excluding: ["disk7"]))
        XCTAssertFalse(Drive.allowed(disk, name: "disk7s1", excluding: []))
        let invalid: Report = ["Internal": true, "WholeDisk": false, "WritableMedia": false, "DeviceBlockSize": 4096,
                               "VirtualOrPhysical": "Virtual", "TotalSize": Drive.minimumBytes(intelApps: false) - 512]
        for (key, value) in invalid {
            var changed = disk
            changed[key] = value
            XCTAssertFalse(Drive.allowed(changed, name: "disk7", excluding: []), key)
            changed[key] = nil
            XCTAssertFalse(Drive.allowed(changed, name: "disk7", excluding: []), key)
        }
    }

    func testProgressMeasuresEachPassByBytes() {
        let line = ByteProgress.description("Writing", done: 500_000_000, total: 2_000_000_000, elapsed: 25)
        XCTAssertTrue(line.contains("25%"))
        XCTAssertTrue(line.contains("20.0 MB/s"))
        XCTAssertTrue(line.contains("ETA 01:15"))
        let complete = ByteProgress.description("Verifying", done: 2_000_000_000, total: 2_000_000_000, elapsed: 40)
        XCTAssertTrue(complete.contains("100%"))
        XCTAssertFalse(complete.contains("ETA"))
    }

    func testSkipDoesNotShortenWritesOrBypassInputChecks() throws {
        let target = dir.appendingPathComponent("disk")
        let input = dir.appendingPathComponent("part")
        let data = Data(repeating: 7, count: 512)
        try data.write(to: input)
        let entry = Extent(file: input.path, offset: 0, skip: 0, length: 512)
        let end = Extent(file: input.path, offset: 1024, skip: 0, length: 512)
        for verify in [false, true] {
            try Data(count: 1536).write(to: target)
            let handle = try FileHandle(forUpdating: target)
            defer { try? handle.close() }
            XCTAssertThrowsError(try transfer([entry, entry], to: handle, capacity: 1536, verify: verify))
            var checks = 0
            let result = try transfer([entry, end], to: handle, capacity: 1536, verify: verify) {
                checks += 1
                return checks == 2
            }
            XCTAssertFalse(result)
            XCTAssertEqual(checks, verify ? 2 : 0)
            XCTAssertEqual(try Data(contentsOf: target), data + Data(count: 512) + data)
        }
    }

    func testFailedVerificationIsNeverASkip() throws {
        let target = dir.appendingPathComponent("disk")
        let source = dir.appendingPathComponent("part")
        try Data(count: 512).write(to: target)
        try Data(repeating: 1, count: 512).write(to: source)
        let entry = Extent(file: source.path, offset: 0, skip: 0, length: 512)
        let handle = try FileHandle(forUpdating: target)
        defer { try? handle.close() }
        XCTAssertThrowsError(try transfer([entry], to: handle, capacity: 512) {
            do { try Data(count: 512).write(to: target) }
            catch { XCTFail(error.localizedDescription) }
            return false
        }) { error in
            XCTAssertTrue(error.localizedDescription.contains("Read-back verification failed"))
        }
    }

    func testInteriorExtentOfSparseImage() throws {
        let image = dir.appendingPathComponent("target")
        let input = dir.appendingPathComponent("source")
        try Data(repeating: 0, count: 512).write(to: image)
        try Data(repeating: 7, count: 1536).write(to: input)
        let handle = try FileHandle(forUpdating: image)
        defer { try? handle.close() }
        for (start, size) in [(512, 2048), (1536, 1536)] {
            let bad = Extent(file: input.path, offset: 0, skip: Int64(start), length: 512, sourceSize: Int64(size))
            XCTAssertThrowsError(try transfer([bad], to: handle, capacity: 512))
        }
        let middle = Extent(file: input.path, offset: 0, skip: 512, length: 512, sourceSize: 1536)
        XCTAssertTrue(try transfer([middle], to: handle, capacity: 512))
        XCTAssertEqual(try Data(contentsOf: image), Data(repeating: 7, count: 512))
    }

    func testWriteAndReadBackOnlyInsideRanges() throws {
        let image = dir.appendingPathComponent("image")
        let input = dir.appendingPathComponent("source")
        let original = Data(repeating: 3, count: 2048)
        try original.write(to: image)
        try Data(repeating: 9, count: 1024).write(to: input)
        let handle = try FileHandle(forUpdating: image)
        defer { try? handle.close() }
        let entry = Extent(file: input.path, offset: 512, skip: 512, length: 512)
        for offset in [513, -512, 2048, 512] {
            let bad = Extent(file: input.path, offset: Int64(offset), skip: 512, length: 512)
            XCTAssertThrowsError(try transfer([entry, bad], to: handle, capacity: 2048))
            XCTAssertEqual(try Data(contentsOf: image), original)
        }
        XCTAssertTrue(try transfer([entry], to: handle, capacity: 2048))
        var expected = original
        expected[512..<1024] = Data(repeating: 9, count: 512)
        XCTAssertEqual(try Data(contentsOf: image), expected)
    }

    func testRetryWriteKeepsPreparedFilesUntilSucceededOrDeclined() throws {
        var attempts = 0
        try Preparation.retryWrite(interactive: true) {
            attempts += 1
            if attempts < 3 { throw SetupError("Unmount of disk4 failed") }
        } shouldRetry: { _ in true }
        XCTAssertEqual(attempts, 3)

        attempts = 0
        XCTAssertThrowsError(try Preparation.retryWrite(interactive: true) {
            attempts += 1
            throw SetupError("Unmount of disk4 failed")
        } shouldRetry: { _ in false })
        XCTAssertEqual(attempts, 1)

        attempts = 0
        XCTAssertThrowsError(try Preparation.retryWrite(interactive: false) {
            attempts += 1
            throw SetupError("Unmount of disk4 failed")
        } shouldRetry: { _ in XCTFail("non-interactive must not prompt"); return true })
        XCTAssertEqual(attempts, 1)

        attempts = 0
        XCTAssertThrowsError(try Preparation.retryWrite(interactive: true) {
            attempts += 1
            throw SetupError("Write failed")
        } shouldRetry: { _ in throw SetupError("Drive changed. Start over.") }) {
            XCTAssertEqual($0.localizedDescription, "Drive changed. Start over.")
        }
        XCTAssertEqual(attempts, 1)
    }

    func testInterruptRemovesPreparedFiles() throws {
        let fm = FileManager.default, previous = fm.currentDirectoryPath
        XCTAssertTrue(fm.changeCurrentDirectoryPath(dir.path))
        defer { XCTAssertTrue(fm.changeCurrentDirectoryPath(previous)) }
        try fm.createDirectory(atPath: "tools/prepare", withIntermediateDirectories: true)
        // Stands in for Ctrl-C, which reaches the installer and its tool alike.
        try #"""
            import os, signal, sys
            open(os.path.join(sys.argv[sys.argv.index("--work") + 1], "kcpassword"), "w").close()
            os.kill(os.getppid(), signal.SIGINT)
            os.kill(os.getpid(), signal.SIGINT)
            """#.write(toFile: "tools/prepare/prepare.py", atomically: true, encoding: .utf8)
        let request = Preparation(release: try Catalog.resolve("26B131"), archive: dir, runtime: nil)
        XCTAssertThrowsError(try request.assemble(for: nil, account: nil) { _ in }) {
            XCTAssertEqual($0.localizedDescription, "Cancelled.")
        }
        XCTAssertEqual(try fm.contentsOfDirectory(atPath: "build/prepare"), [])
    }

    func testInterruptEndsAPrompt() {
        let input = Pipe(), terminal = dup(STDIN_FILENO), reader = pthread_self()
        dup2(input.fileHandleForReading.fileDescriptor, STDIN_FILENO)
        let restore = catchInterrupts()
        defer { restore(); dup2(terminal, STDIN_FILENO); close(terminal) }
        DispatchQueue.global().asyncAfter(deadline: .now() + 0.2) { pthread_kill(reader, SIGINT) }
        // Ends the test if the prompt keeps waiting.
        DispatchQueue.global().asyncAfter(deadline: .now() + 2) { input.fileHandleForWriting.write(Data("late\n".utf8)) }
        XCTAssertNil(readPrompt())
    }

    func testInterruptedToolIsNotRetried() {
        XCTAssertThrowsError(try Preparation.retryWrite(interactive: true) {
            try Command.run("/bin/sh", ["-c", "kill -INT $$"])
        } shouldRetry: { _ in XCTFail("Ctrl-C must not prompt"); return false }) {
            XCTAssertEqual($0.localizedDescription, "Cancelled.")
        }
        interrupted = 0
    }
}
