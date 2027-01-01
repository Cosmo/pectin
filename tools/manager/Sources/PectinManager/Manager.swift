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
    static let channel = "dev4"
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
            if destination == .backups { listBackups() }
            if destination == .boot || destination == .software { refresh() }
        }
    }

    func perform(_ work: @escaping () async throws -> Void) {
        guard !busy else { return }
        busy = true
        message = nil
        problem = nil
        Task {
            defer { busy = false }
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
                if self.page == .backups { self.listBackups() }
            }
        }
    }

    func update(_ new: Volume) {
        review = nil
        matched = false
        volume = new
        document = nil
        staged = new.path.map { FileManager.default.fileExists(atPath: $0.appendingPathComponent("update.sh").path) } ?? false
    }

    func toggle() {
        guard let v = volume else { return }
        perform {
            self.volume = nil
            self.update(try await self.service.toggle(v))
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
            self.message = "Saved and verified"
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

    func checkPair() {
        guard let v = volume, mounted, staged else { return }
        matched = false
        review = nil
        receipt = nil
        perform {
            self.review = try await self.service.checkPair(v)
        }
    }

    func applyPair() {
        guard let approval = review, matched, approval.volume == volume else { return }
        matched = false
        review = nil
        perform {
            do {
                self.update(try await self.service.applyPair(approval))
                self.receipt = approval.operation == .install ? "New kernel and Metal installed" : "Original kernel and Metal restored"
            } catch {
                self.volume = nil
                self.staged = false
                if let live = try? await self.service.inspect() { self.update(live) }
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
