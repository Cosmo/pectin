import SwiftUI
import PectinCore

@main
struct PectinManager: App {
    @StateObject private var model = Manager()
    @NSApplicationDelegateAdaptor(ManagerDelegate.self) private var delegate

    var body: some Scene {
        Window("Pectin Manager", id: "manager") {
            RootView(model: model)
                .interactiveDismissDisabled(model.busy || model.dirty)
                .onAppear {
                    delegate.model = model
                    model.refresh()
                }
        }
        .defaultSize(width: 890, height: 596)
        .commands {
            CommandGroup(replacing: .appSettings) {
                Button("Settings…") { model.select(.settings) }
                    .keyboardShortcut(",")
            }
        }
    }
}

@MainActor final class ManagerDelegate: NSObject, NSApplicationDelegate {
    weak var model: Manager?
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        if model?.busy == true { return .terminateCancel }
        guard model?.dirty == true else { return .terminateNow }
        let alert = NSAlert()
        alert.messageText = "Discard unsaved BOOT changes?"
        alert.addButton(withTitle: "Cancel")
        alert.addButton(withTitle: "Discard")
        return alert.runModal() == .alertSecondButtonReturn ? .terminateNow : .terminateCancel
    }
}
