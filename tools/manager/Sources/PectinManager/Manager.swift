import SwiftUI
import PectinCore

enum Page: String, CaseIterable, Identifiable {
    case overview = "Overview", software = "Software Update", boot = "Boot Manager"
    case config = "Boot Configuration", backups = "Backups", hardware = "Hardware"
    case diagnostics = "Diagnostics", settings = "Settings"
    var id: String { rawValue }
    var symbol: String {
        switch self {
        case .overview: return "square.grid.2x2"
        case .software: return "arrow.triangle.2.circlepath"
        case .boot: return "externaldrive"
        case .config: return "slider.horizontal.3"
        case .backups: return "clock.arrow.circlepath"
        case .hardware: return "cpu"
        case .diagnostics: return "waveform.path.ecg"
        case .settings: return "gearshape"
        }
    }
}

@MainActor final class Manager: ObservableObject {
    static let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "Development"
    static let channel = "Build " + (Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "–")
    @Published var latest: ManagerRelease?
    @Published var available: NetworkUpdate?
    @Published var installed: InstalledPair?
    @Published var lastVerified: InstalledPair?
    @Published var copies: [Recovery] = []
    @Published var chosen: Recovery?
    @Published var checking = false
    @Published var releaseError: String?
    @Published var feedError: String?
    @Published var pairError: String?
    @Published var lastCheck: Date?
    @Published var phase: String?
    @Published var restart = false
    @Published var server = UserDefaults.standard.string(forKey: "otaServer") ?? ""
    @Published var address = UserDefaults.standard.string(forKey: "otaServer") ?? ""
    @Published var automatic = (UserDefaults.standard.object(forKey: "autoCheck") as? Bool) ?? true {
        didSet { UserDefaults.standard.set(automatic, forKey: "autoCheck") }
    }
    private static let session: String? = {
        var size = 0
        guard sysctlbyname("kern.bootsessionuuid", nil, &size, nil, 0) == 0, size > 1 else { return nil }
        var value = [CChar](repeating: 0, count: size)
        guard sysctlbyname("kern.bootsessionuuid", &value, &size, nil, 0) == 0 else { return nil }
        return String(cString: value)
    }()
    var newerApp: Bool { latest?.isNewer(than: Self.version) == true }
    var pairState: PairState? { available.flatMap { installed?.state(for: $0) } }
    var hasNews: Bool { newerApp || pairState == .old || (!mounted && available.map { lastVerified?.state(for: $0) == .old } == true) }
    var canApply: Bool { (chosen != nil || matched) && !board.simulated && !busy }
    let board: Board
    let service: BootService
    @Published var page = Page.overview
    @Published var volume: Volume?
    @Published var busy = false
    @Published var problem: String?
    @Published var message: String?
    @Published var document: BootDocument?
    @Published var draft = ""
    @Published var staged = false
    @Published var review: PairReview?
    @Published var matched = false
    @Published var confirmPair = false
    @Published var receipt: String?
    @Published var savedFiles: [URL] = []
    @Published var confirmSave = false
    @Published var discard = false
    private var next: (() -> Void)?

    init(previewFolder: URL? = nil) {
        #if arch(x86_64)
        let demo = true
        #else
        let demo = false
        #endif
        board = Board.read(simulated: demo)
        let support = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("Pectin Manager")
        #if arch(x86_64)
        let simulation = previewFolder ?? support.appendingPathComponent("Simulation")
        service = BootService(simulation: simulation.appendingPathComponent("BOOT"),
                              backups: simulation.appendingPathComponent("Backups"))
        #else
        service = BootService(simulation: nil, backups: support.appendingPathComponent("Backups"))
        #endif
    }

    var dirty: Bool { document.map { $0.text != draft } ?? false }
    var mounted: Bool { volume?.mounted == true }
    var status: String { volume == nil ? "Unavailable" : mounted ? "Mounted" : "Unmounted" }
    var validation: String? { document?.validationError(draft) }
    var summary: String {
        let b = board
        return """
        Pectin Manager \(Self.version) (\(Self.channel))
        \(b.simulated ? "Simulation" : "Native") • \(b.model)
        macOS \(b.os) (\(b.build)) • \(b.arch)
        \(b.chip) • \(b.memory)
        BOOT: \(status) • \(volume?.device ?? "Unknown")
        """
    }

    func leaving(_ action: @escaping () -> Void) {
        if dirty { next = action; discard = true } else { action() }
    }

    func discardDraft() {
        let action = next
        next = nil
        draft = document?.text ?? ""
        action?()
    }

    func select(_ destination: Page) {
        guard !busy, page != destination else { return }
        leaving { [weak self] in
            guard let self else { return }
            page = destination
            message = nil
            if destination == .config { edit(.config) }
            if [.boot, .software, .backups].contains(destination) { refresh() }
        }
    }

    func perform(_ work: @escaping () async throws -> Void) {
        guard !busy else { return }
        busy = true
        message = nil
        problem = nil
        Task {
            defer { busy = false; phase = nil }
            do { try await work() }
            catch { problem = error.localizedDescription }
        }
    }

    func refresh() {
        leaving { [weak self] in
            guard let self else { return }
            perform {
                self.volume = nil
                self.document = nil
                try self.update(await self.service.inspect())
                if self.page == .config { try await self.load(.config) }
                await self.inventory()
            }
        }
    }

    func update(_ new: Volume) {
        review = nil
        matched = false
        installed = nil
        copies = []
        chosen = nil
        pairError = nil
        if !board.simulated, let session = Self.session {
            restart = UserDefaults.standard.string(forKey: "restart-" + new.root.uuidString) == session
        }
        volume = new
        lastVerified = UserDefaults.standard.data(forKey: "pair-" + new.root.uuidString).flatMap {
            try? JSONDecoder().decode(InstalledPair.self, from: $0)
        }
        document = nil
        staged = new.path.map { FileManager.default.fileExists(atPath: $0.appendingPathComponent("update.sh").path) } ?? false
    }

    func toggle() {
        guard let v = volume else { return }
        perform {
            self.volume = nil
            self.update(try await self.service.toggle(v))
            await self.inventory()
            if self.page == .config { try await self.load(.config) }
        }
    }

    func finder() {
        guard let v = volume else { return }
        perform {
            let path = try await self.service.folder(v)
            if !NSWorkspace.shared.open(path) { throw ManagerError("Finder could not open BOOT.") }
        }
    }

    private func load(_ file: BootFile) async throws {
        guard let v = volume, v.mounted else { return }
        let result = try await service.load(file, from: v)
        draft = result.text
        document = result
    }

    func edit(_ file: BootFile) {
        leaving { [weak self] in
            guard let self else { return }
            perform { try await self.load(file) }
        }
    }

    func save() {
        guard let original = document, validation == nil, dirty else { return }
        let text = draft
        perform {
            let result = try await self.service.save(original, text: text)
            self.draft = result.text
            self.document = result
            self.review = nil
            self.message = "Saved and verified"
            self.markRestart()
        }
    }

    func previewBackup(_ url: URL) {
        guard let v = volume, savedFiles.contains(url) else { return }
        perform {
            let (current, recovered) = try await self.service.previewBackup(url, on: v)
            self.document = current
            self.draft = recovered
            self.page = .config
            self.message = self.dirty ? "Review before saving" : "Already current"
        }
    }

    func markRestart() {
        guard !board.simulated, let volume else { return }
        restart = true
        if let session = Self.session {
            UserDefaults.standard.set(session, forKey: "restart-" + volume.root.uuidString)
        }
    }

    func remember(_ value: InstalledPair?) {
        guard let volume, !board.simulated else { return }
        lastVerified = value
        UserDefaults.standard.set(value.flatMap { try? JSONEncoder().encode($0) }, forKey: "pair-" + volume.root.uuidString)
    }

    func inventory() async {
        listBackups()
        guard let v = volume, !board.simulated else { return }
        do { copies = try await service.recoveries(v) }
        catch { pairError = error.localizedDescription }
        guard mounted, page != .config && page != .boot else { return }
        phase = "Reading installed versions…"
        do {
            installed = try await service.installedPair(v)
            remember(installed)
        }
        catch { pairError = error.localizedDescription }
    }

    func saveAddress() {
        let value = address.trimmingCharacters(in: .whitespacesAndNewlines)
        do {
            if !value.isEmpty { _ = try NetworkUpdate.endpoint(value) }
            UserDefaults.standard.set(value, forKey: "otaServer")
            address = value
            server = value
            problem = nil
            available = nil
            checkOnline()
        } catch { problem = error.localizedDescription }
    }

    func checkOnline() {
        guard !checking else { return }
        checking = true
        latest = nil
        available = nil
        releaseError = nil
        feedError = nil
        Task {
            defer { checking = false; lastCheck = Date() }
            async let app = ManagerRelease.latest()
            if !server.isEmpty {
                do { available = try await NetworkUpdate.check(server) }
                catch { feedError = error.localizedDescription }
            }
            do { latest = try await app }
            catch { releaseError = error.localizedDescription }
        }
    }

    func prepare(_ copy: Recovery? = nil) {
        guard let v = volume, !board.simulated else { return }
        let offer = available
        review = nil
        matched = false
        chosen = nil
        receipt = nil
        perform {
            var disk = v
            if !v.mounted {
                self.phase = "Mounting BOOT…"
                disk = try await self.service.toggle(v)
                self.update(disk)
            }
            let item: Recovery
            if let copy { item = copy }
            else if let offer {
                item = try await self.service.stage(offer, on: disk) { step in
                    await self.showProgress(step)
                }
            } else { throw ManagerError("Check for updates first.") }
            await self.inventory()
            self.phase = "Verifying the backup and both Metal signatures…"
            let result = try await self.service.checkPair(disk, recovery: item)
            self.chosen = item
            self.review = result
            self.page = .software
        }
    }

    private func showProgress(_ value: String) { phase = value }

    func checkPair() {
        guard let v = volume, mounted, staged else { return }
        chosen = nil
        phase = "Checking the staged package…"
        matched = false
        review = nil
        receipt = nil
        perform {
            self.review = try await self.service.checkPair(v)
        }
    }

    func applyPair() {
        guard let approval = review, canApply, approval.volume == volume else { return }
        let recovery = chosen
        phase = approval.operation == .install ? "Installing and verifying system files…" : "Restoring and verifying system files…"
        matched = false
        review = nil
        perform {
            do {
                self.update(try await self.service.applyPair(approval, recovery: recovery))
                self.markRestart()
                self.remember(approval.operation == .install ? recovery?.target : recovery?.previous)
                await self.inventory()
                let scope = approval.firmwareCount > 0 ? "Kernel, Metal and firmware" : "Kernel and Metal"
                self.receipt = scope + (approval.operation == .install ? " installed" : " restored")
            } catch {
                self.volume = nil
                self.staged = false
                if let live = try? await self.service.inspect() { self.update(live); await self.inventory() }
                throw error
            }
        }
    }

    func listBackups() {
        guard let v = volume else { savedFiles = []; return }
        let folder = service.backups.appendingPathComponent(v.partition.uuidString)
        savedFiles = ((try? FileManager.default.contentsOfDirectory(at: folder,
                       includingPropertiesForKeys: nil)) ?? []).filter { $0.pathExtension == "txt" }
            .sorted { $0.lastPathComponent > $1.lastPathComponent }
    }
}
