// Run only from the Intel test harness. No physical media or administrator prompts.
import AppKit
import SwiftUI
@testable import PectinCore

@main
struct Preview {
    @MainActor static func main() {
        let app = NSApplication.shared
        app.setActivationPolicy(.accessory)
        app.appearance = NSAppearance(named: .darkAqua)
        Task { @MainActor in
            do { try await render() }
            catch { print("Preview failed: \(error)"); exit(1) }
            exit(0)
        }
        app.run()
    }

    @MainActor static func render() async throws {
        let output = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)
        let sandbox = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: sandbox) }
        let model = Manager(previewFolder: sandbox)
        precondition(model.board.simulated)
        let host = NSHostingView(rootView: RootView(model: model).environment(\.colorScheme, .dark))
        let window = NSWindow(contentRect: NSRect(x: -3000, y: 0, width: 890, height: 596),
                              styleMask: [.titled, .closable, .miniaturizable, .resizable],
                              backing: .buffered, defer: false)
        window.title = "Pectin Manager"
        window.appearance = NSAppearance(named: .darkAqua)
        window.contentView = host
        window.orderBack(nil)
        defer { window.orderOut(nil) }
        func wait() async throws {
            for _ in 0..<100 where model.busy { try await Task.sleep(nanoseconds: 50_000_000) }
            if let error = model.problem { throw NSError(domain: error, code: 1) }
            precondition(!model.busy)
            try await Task.sleep(nanoseconds: 220_000_000)
        }
        func snapshot(_ label: String) throws {
            host.layoutSubtreeIfNeeded()
            window.display()
            let target = host.superview ?? host
            let rect = target.bounds
            let rep = target.bitmapImageRepForCachingDisplay(in: rect)!
            target.cacheDisplay(in: rect, to: rep)
            try rep.representation(using: .png, properties: [:])!.write(to: output.appendingPathComponent(label + ".png"))
        }
        model.refresh()
        try await wait()
        try snapshot("Overview")
        model.latest = ManagerRelease(version: "0.3.0")
        model.select(.settings)
        try await wait()
        try snapshot("Settings")
        model.select(.boot)
        try await wait()
        model.toggle()
        try await wait()
        precondition(model.mounted)
        try snapshot("BootManager")
        model.select(.software)
        try await wait()
        model.staged = true
        model.review = PairReview(volume: model.volume!, digest: String(repeating: "abcd", count: 16),
                                  state: .old, before: "3a5d830cd501", after: "717ea3566421")
        try await wait()
        try snapshot("SoftwareUpdate")
        model.review = nil
        model.latest = ManagerRelease(version: Manager.version)
        model.restart = true
        try await wait()
        try snapshot("Current")
        model.restart = false
        model.matched = true
        model.select(.boot)
        try await wait()
        precondition(model.review == nil && !model.matched)
        model.select(.config)
        try await wait()
        try snapshot("Configuration")
        precondition(model.document?.file == .config)
        model.draft += "# change\n"
        model.select(.boot)
        precondition(model.discard && model.page == .config)
        model.discard = false
        model.discardDraft()
        try await wait()
        precondition(model.page == .boot)
        model.select(.config)
        try await wait()
        model.draft += "# verified edit\n"
        model.save()
        try await wait()
        precondition(!model.dirty && model.message != nil)
        model.edit(.command)
        try await wait()
        model.draft = "invalid"
        precondition(model.validation != nil)
        model.draft = model.document!.text
        model.select(.backups)
        try await wait()
        precondition(model.savedFiles.count == 1)
        model.previewBackup(model.savedFiles[0])
        try await wait()
        precondition(model.page == .config && model.dirty && !model.draft.contains("# verified edit"))
        model.save()
        try await wait()
        model.select(.backups)
        try await wait()
        precondition(model.savedFiles.count == 2)
        try snapshot("Backups")
        model.select(.boot)
        try await wait()
        model.toggle()
        try await wait()
        precondition(!model.mounted)
        print("Intel SwiftUI preview and editor flow passed.")
    }
}
