import SwiftUI
import PectinCore

struct Overview: View {
    @ObservedObject var model: Manager
    var body: some View {
        VStack(spacing: 16) {
            Card {
                VStack(spacing: 6) {
                    if let name = model.board.image,
                       let icon = Bundle.main.url(forResource: name, withExtension: "icns"),
                       let image = NSImage(contentsOf: icon) {
                        Image(nsImage: image).resizable().interpolation(.high).scaledToFit()
                            .frame(width: 245, height: 135)
                            .scaleEffect(name == "RaspberryPi5" ? 1.9 : 1.1)
                            .accessibilityLabel(model.board.title)
                    } else {
                        Image(systemName: "cpu").font(.system(size: 60)).frame(height: 135)
                    }
                    Text(model.board.title).font(.system(size: 20, weight: .semibold))
                    Text("macOS \(model.board.os) (\(model.board.build))").foregroundStyle(.secondary)
                }.frame(maxWidth: .infinity)
            }
            Card {
                Row(title: "Architecture", value: model.board.arch)
                Row(title: "Memory", value: model.board.memory)
                Divider()
                Row(title: "BOOT filesystem", value: model.volume == nil ? "Unknown" : "FAT32")
                HStack {
                    Text("BOOT status").foregroundStyle(.secondary)
                    Spacer()
                    Status(model: model)
                }
            }
            Button { model.select(.boot) } label: {
                HStack { Text("Boot Manager"); Image(systemName: "chevron.right").font(.caption) }
                    .frame(maxWidth: .infinity)
            }.controlSize(.large).disabled(model.busy)
        }
    }
}

struct Status: View {
    @ObservedObject var model: Manager
    var body: some View {
        HStack(spacing: 7) {
            Circle().fill(model.mounted ? Color.green : Color.secondary).frame(width: 7, height: 7)
            Text(model.status).fontWeight(.medium)
        }
    }
}

struct MountButton: View {
    @ObservedObject var model: Manager
    var body: some View {
        Button(model.mounted ? "Unmount" : "Mount BOOT") { model.toggle() }
            .disabled(model.volume == nil || model.busy)
    }
}

struct BootView: View {
    @ObservedObject var model: Manager
    var body: some View {
        Card {
            HStack(spacing: 15) {
                Image(systemName: "externaldrive.fill").font(.system(size: 36)).foregroundStyle(.secondary)
                VStack(alignment: .leading, spacing: 5) {
                    Text("BOOT").font(.title2.bold())
                    Status(model: model)
                }
                Spacer()
                MountButton(model: model).controlSize(.large)
            }
            if let volume = model.volume {
                Divider()
                Row(title: "Device", value: volume.device)
                Row(title: "Format", value: "FAT32")
                if let url = volume.path {
                    Row(title: "Location", value: model.board.simulated ? "Simulation/BOOT" : url.path)
                    Row(title: "Access", value: volume.writable ? "Read and write" : "Read only")
                }
            }
        }
        if let volume = model.volume {
            Card {
                Row(title: "System partition", value: volume.root.uuidString)
                Divider()
                Row(title: "BOOT partition", value: volume.partition.uuidString)
            }.font(.callout)
        }
        if model.mounted {
            HStack {
                Button("Show in Finder") { model.finder() }
                Spacer()
                Button("Boot Configuration") { model.select(.config) }.buttonStyle(.borderedProminent)
            }.controlSize(.large).disabled(model.busy)
        }
    }
}

struct ConfigurationView: View {
    @ObservedObject var model: Manager
    var body: some View {
        if !model.mounted {
            VStack(spacing: 0) {
                EmptyState(symbol: "externaldrive", title: "BOOT is not mounted",
                           detail: "Mount it to view config.txt and cmdline.txt.")
                MountButton(model: model).controlSize(.large)
                Spacer()
            }
        } else {
            HStack {
                Picker("File", selection: Binding(get: { model.document?.file ?? .config }, set: { model.edit($0) })) {
                    ForEach(BootFile.allCases) { file in Text(file.rawValue).tag(file) }
                }.labelsHidden().pickerStyle(.segmented).frame(width: 248)
                Spacer()
                if model.dirty { Text("Edited").foregroundStyle(.secondary) }
                if let message = model.message { Label(message, systemImage: "checkmark.circle").foregroundStyle(.green) }
            }.disabled(model.busy)
            if let doc = model.document {
                Label(model.dirty ? "Save to create a backup. Restart to apply changes." :
                    "Changes take effect after a restart.", systemImage: "clock.arrow.circlepath")
                    .font(.callout).foregroundStyle(.secondary)
                TextEditor(text: $model.draft)
                    .font(.system(size: 13, design: .monospaced))
                    .scrollContentBackground(.hidden).padding(12)
                    .background(Color.primary.opacity(0.045), in: RoundedRectangle(cornerRadius: 10))
                    .overlay(RoundedRectangle(cornerRadius: 10).stroke(Color.primary.opacity(0.11)))
                    .disabled(model.busy || model.volume?.writable != true)
                    .autocorrectionDisabled().id(doc.file)
                    .onChange(of: model.draft) { _, _ in if model.dirty { model.message = nil } }
                if let validation = model.validation {
                    Label(validation, systemImage: "exclamationmark.triangle").foregroundStyle(.orange)
                }
                HStack {
                    Text(model.volume?.writable == true ? "\(model.draft.utf8.count) bytes" : "Read only")
                        .font(.callout).foregroundStyle(.secondary)
                    Spacer()
                    Button("Revert") { model.draft = doc.text }.disabled(!model.dirty)
                    Button("Save…") { model.confirmSave = true }
                        .keyboardShortcut("s")
                        .buttonStyle(.borderedProminent)
                        .disabled(!model.dirty || model.validation != nil || model.volume?.writable != true)
                }.disabled(model.busy).controlSize(.large)
            } else {
                Spacer()
            }
        }
    }
}
