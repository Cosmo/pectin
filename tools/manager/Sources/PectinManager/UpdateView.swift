import SwiftUI
import PectinCore

struct UpdateView: View {
    @ObservedObject var model: Manager

    var body: some View {
        Card {
            if let message = model.receipt, !model.mounted {
                Label(message, systemImage: "checkmark.circle.fill").font(.headline).foregroundStyle(.green)
                Text("BOOT was unmounted. Restart when ready.").foregroundStyle(.secondary)
                Button("Open Boot Manager") { model.select(.boot) }
            } else if model.board.simulated && model.review == nil {
                Label("Simulation", systemImage: "macwindow").font(.headline)
                Text("To install a staged update, open Pectin Manager on your Pi.").foregroundStyle(.secondary)
            } else if !model.mounted {
                Label("Local update", systemImage: "shippingbox").font(.headline)
                Text("Mount BOOT to check for an update from Pectin Imager.").foregroundStyle(.secondary)
                MountButton(model: model)
            } else if !model.staged {
                Label("No staged update", systemImage: "externaldrive").font(.headline)
                Text("In Pectin Imager, choose Update a drive and stage a kernel and Metal package.")
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                Button("Refresh") { model.refresh() }
            } else if let approval = model.review {
                Label(approval.state == .mixed ? "Recovery required" :
                      approval.state == .new ? "New pair installed" : "Ready to install",
                      systemImage: approval.state == .mixed ? "exclamationmark.triangle" : "checkmark.shield")
                    .font(.headline).foregroundStyle(approval.state == .mixed ? Color.orange : Color.green)
                if approval.state == .mixed {
                    Text("Kernel and Metal do not match. Restore both before restarting.").foregroundStyle(.orange)
                }
                Row(title: "Original kernel", value: approval.before)
                Row(title: "New kernel", value: approval.after)
                Divider()
                Text(approval.code).font(.system(size: 17, weight: .semibold, design: .monospaced))
                    .textSelection(.enabled).help(approval.digest)
                Toggle("This code matches Pectin Imager on my computer", isOn: $model.matched)
                    .toggleStyle(.checkbox)
                HStack {
                    Button("Check Again") { model.checkPair() }
                    Spacer()
                    Button(approval.operation == .install ? "Install…" : "Restore…") { model.confirmPair = true }
                        .buttonStyle(.borderedProminent).disabled(!model.matched || model.board.simulated)
                }
            } else {
                Label("Kernel and Metal", systemImage: "shippingbox.fill").font(.headline)
                Text("Check the staged files against this installation.").foregroundStyle(.secondary)
                Button("Check Update") { model.checkPair() }.buttonStyle(.borderedProminent)
            }
        }
        .disabled(model.busy)
        .alert(model.review?.operation == .install ? "Install kernel and Metal?" : "Restore the original pair?",
               isPresented: $model.confirmPair) {
            Button("Cancel", role: .cancel) {}
            Button(model.review?.operation == .install ? "Install" : "Restore") { model.applyPair() }
        } message: {
            Text("Close files on BOOT. Keep power connected until verification and unmount finish. Keep the staged folder for recovery.")
        }
    }
}
