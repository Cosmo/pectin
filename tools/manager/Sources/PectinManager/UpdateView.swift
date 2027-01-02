import SwiftUI
import PectinCore

struct UpdateView: View {
    @ObservedObject var model: Manager

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            if let receipt = model.receipt {
                Label(receipt, systemImage: "checkmark.circle.fill").font(.headline).foregroundStyle(.green)
            }
            if let approval = model.review { confirmation(approval) }
            else { system }
            application
            if model.review == nil && model.mounted && model.staged {
                Card {
                    HStack {
                        Label("Package on BOOT", systemImage: "externaldrive")
                        Spacer()
                        Button("Check Imager Package…") { model.checkPair() }
                    }
                }
            }
        }
        .disabled(model.busy)
        .alert(model.review?.operation == .install ? "Install this update?" : "Restore this backup?",
               isPresented: $model.confirmPair) {
            Button("Cancel", role: .cancel) {}
            Button(model.review?.operation == .install ? "Install" : "Restore") { model.applyPair() }
        } message: {
            Text("Close files on BOOT and keep power connected. All files will be verified again before BOOT is unmounted. Restart to apply the change.")
        }
    }

    private var application: some View {
        Card {
            HStack {
                Label("Pectin Manager", systemImage: "app.badge").font(.headline)
                Spacer()
                Text("Installed \(Manager.version)").foregroundStyle(.secondary)
            }
            if model.checking {
                ProgressView("Checking for updates…").controlSize(.small)
            } else if let release = model.latest {
                if model.newerApp {
                    Label("Version \(release.version) is available", systemImage: "arrow.down.circle.fill")
                        .foregroundStyle(Color.accentColor)
                    Text("Quit Manager after downloading. Unzip the new app and move it to Applications.")
                        .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                    HStack {
                        Link("Release Notes", destination: release.page)
                        Spacer()
                        Link("Download for ARM64 ↗", destination: release.download).buttonStyle(.borderedProminent)
                    }
                } else {
                    Label("Pectin Manager is up to date", systemImage: "checkmark.circle.fill").foregroundStyle(.green)
                }
            } else if let error = model.releaseError {
                Text(error).foregroundStyle(.orange)
                Link("View GitHub Releases ↗", destination: ManagerRelease.releases)
            }
            Divider()
            HStack {
                if let date = model.lastCheck {
                    Text("Last check \(date.formatted(date: .abbreviated, time: .shortened))")
                        .font(.callout).foregroundStyle(.secondary)
                }
                Spacer()
                Button("Check for Updates") { model.checkOnline() }.disabled(model.checking)
            }
        }
    }

    private var system: some View {
        Card {
            HStack {
                Image(systemName: "cpu").font(.system(size: 24)).foregroundStyle(Color.accentColor)
                    .frame(width: 42, height: 42)
                    .background(Color.accentColor.opacity(0.12), in: RoundedRectangle(cornerRadius: 11))
                VStack(alignment: .leading, spacing: 3) {
                    Text("Pectin system files").font(.title3.bold())
                    Text("macOS \(model.board.os) · \(model.board.build)").foregroundStyle(.secondary)
                }
                Spacer()
                if !model.mounted && !model.board.simulated { MountButton(model: model) }
            }
            if let pair = model.installed {
                HStack {
                    fingerprint("Installed kernel", pair.kernel)
                    Spacer()
                    fingerprint("Installed Metal", pair.driver)
                }
            } else if !model.mounted && !model.board.simulated {
                if let pair = model.lastVerified {
                    HStack {
                        fingerprint("Last verified kernel", pair.kernel)
                        Spacer()
                        fingerprint("Last verified Metal", pair.driver)
                    }
                }
                Text("Mount BOOT to compare the files on this Pi.").foregroundStyle(.secondary)
            }
            if let error = model.pairError { Text(error).foregroundStyle(.orange) }
            Divider()
            if model.board.simulated {
                Label("Updates require a Raspberry Pi", systemImage: "macwindow").foregroundStyle(.secondary)
            } else if model.board.build != "26B131" {
                Text("Kernel updates require macOS build 26B131.").foregroundStyle(.orange)
            } else if let update = model.available {
                switch model.pairState {
                case .new:
                    Label("Up to date · \(update.version)", systemImage: "checkmark.circle.fill").foregroundStyle(.green)
                case .old:
                    Label("Update available · \(update.version)", systemImage: "arrow.down.circle.fill")
                        .font(.headline).foregroundStyle(Color.accentColor)
                    Text(update.includesFirmware
                         ? "Includes kernel, Metal and BOOT firmware. A verified backup stays on this Pi."
                         : "A verified backup is saved on this Pi before installation.")
                        .foregroundStyle(.secondary)
                    Button("Download & Review…") { model.prepare() }.buttonStyle(.borderedProminent)
                case .mixed:
                    Label("Files do not match. Restore a backup before restarting.", systemImage: "exclamationmark.triangle.fill")
                        .foregroundStyle(.orange)
                case nil:
                    if !model.mounted && model.lastVerified?.state(for: update) == .old {
                        Label("Update available · \(update.version)", systemImage: "arrow.down.circle.fill")
                            .font(.headline).foregroundStyle(Color.accentColor)
                    } else {
                        Text("Server version \(update.version)").fontWeight(.medium)
                    }
                    if model.installed != nil {
                        Text("This package requires kernel \(update.previous.prefix(12)) and compatible Metal and firmware files.")
                            .foregroundStyle(.orange)
                    }
                }
            } else if model.server.isEmpty {
                HStack {
                    Text("Connect to a signed update source on your network.").foregroundStyle(.secondary)
                    Spacer()
                    Button("Set Up…") { model.select(.settings) }
                }
            } else if let error = model.feedError {
                Text(error).foregroundStyle(.orange)
                Button("Update Settings…") { model.select(.settings) }
            } else {
                Text(model.checking ? "Checking the update source…" : "Check for updates when ready.").foregroundStyle(.secondary)
            }
            if !model.copies.isEmpty {
                Button("View Backups…") { model.select(.backups) }
            }
        }
    }

    private func fingerprint(_ title: String, _ hash: String) -> some View {
        VStack(alignment: .leading, spacing: 3) {
            Text(title).font(.callout).foregroundStyle(.secondary)
            Text(String(hash.prefix(12))).monospaced().textSelection(.enabled).help(hash)
        }
    }

    private func confirmation(_ approval: PairReview) -> some View {
        Card {
            Label(approval.state == .mixed ? "Recovery required" :
                  approval.state == .new ? "Installed on disk" : "Ready to install",
                  systemImage: approval.state == .mixed ? "exclamationmark.triangle" : "checkmark.shield.fill")
                .font(.headline).foregroundStyle(approval.state == .mixed ? Color.orange : Color.green)
            if approval.state == .mixed {
                Text("System files do not match. Restore the backup before restarting.").foregroundStyle(.orange)
            }
            if let copy = model.chosen {
                Row(title: "Verified package", value: copy.version)
                Text("Both versions are saved locally. You can restore the previous version offline in Backups.")
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            if approval.firmwareCount > 0 {
                Row(title: "BOOT firmware", value: "TF-A and \(approval.firmwareCount - 1) device trees and overlays")
                Text("Your settings and NVRAM stay in place. Restart after verification.")
                    .font(.callout).foregroundStyle(.secondary)
            }
            Row(title: "Original kernel", value: approval.before)
            Row(title: "New kernel", value: approval.after)
            Divider()
            if model.chosen == nil {
                Text(approval.code).font(.system(size: 17, weight: .semibold, design: .monospaced))
                    .textSelection(.enabled).help(approval.digest)
                Toggle("This code matches Pectin Imager on my computer", isOn: $model.matched)
                    .toggleStyle(.checkbox)
            }
            HStack {
                Button("Cancel") { model.review = nil; model.chosen = nil; model.matched = false }
                Spacer()
                Button(approval.operation == .install ? "Install…" : "Restore…") { model.confirmPair = true }
                    .buttonStyle(.borderedProminent).disabled(!model.canApply)
            }
        }
    }
}

struct UpdateSettings: View {
    @ObservedObject var model: Manager
    var body: some View {
        Card {
            Toggle("Automatically check for updates", isOn: $model.automatic).toggleStyle(.switch)
            Text("Checks GitHub and your configured server at launch and every six hours while open. Installation always requires confirmation.")
                .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            Divider()
            Label("System update server", systemImage: "network").font(.headline)
            TextField("https://server.example/updates/", text: $model.address).textFieldStyle(.roundedBorder)
                .disabled(model.checking || model.busy)
            Text("Enter the folder containing the signed manifest, or leave it blank to disconnect. For local testing you can use a private IPv4 address.")
                .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            HStack {
                if let error = model.feedError { Text(error).foregroundStyle(.orange) }
                else if let update = model.available { Label("Verified · \(update.version)", systemImage: "checkmark.shield").foregroundStyle(.green) }
                Spacer()
                Button(model.address.isEmpty ? "Disconnect" : "Save & Check") { model.saveAddress() }
                    .disabled(model.checking || model.busy || (model.server.isEmpty && model.address.isEmpty))
            }
        }
    }
}

struct SavedPairs: View {
    @ObservedObject var model: Manager
    var body: some View {
        if let error = model.pairError { Text(error).foregroundStyle(.orange) }
        if !model.copies.isEmpty {
            Text("Pectin system files").font(.headline)
            Card {
                ForEach(model.copies) { copy in
                    HStack {
                        VStack(alignment: .leading, spacing: 3) {
                            Text(copy.version).fontWeight(.semibold)
                            Text("\(copy.before.prefix(12)) → \(copy.after.prefix(12))").monospaced().font(.callout)
                                .foregroundStyle(.secondary)
                        }
                        Spacer()
                        Button("Review…") { model.prepare(copy) }
                    }
                }
                Divider()
                Text("Review checks the files on this Pi before offering Install or Restore. No network connection is needed.")
                    .foregroundStyle(.secondary).font(.callout).fixedSize(horizontal: false, vertical: true)
            }.disabled(model.busy)
        }
    }
}
