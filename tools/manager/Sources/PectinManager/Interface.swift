import SwiftUI
import PectinCore

struct RootView: View {
    @ObservedObject var model: Manager
    @AppStorage("appearance") private var appearance = "Dark"
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        HStack(spacing: 0) {
            sidebar
            Divider()
            VStack(alignment: .leading, spacing: 18) {
                HStack {
                    Text(model.page.rawValue).font(.system(size: 23, weight: .bold))
                    Spacer()
                    if let phase = model.phase { Text(phase).foregroundStyle(.secondary).font(.callout) }
                    if model.busy || model.checking { ProgressView().controlSize(.small) }
                    Button { model.refresh() } label: { Image(systemName: "arrow.clockwise") }
                        .buttonStyle(.borderless).foregroundStyle(.secondary)
                        .help("Refresh BOOT").keyboardShortcut("r").disabled(model.busy)
                }
                if model.review?.state == .mixed || model.pairState == .mixed {
                    Label("Recovery required. Restore both files before restarting.", systemImage: "exclamationmark.triangle.fill")
                        .foregroundStyle(.orange).fontWeight(.medium)
                } else if model.restart {
                    Label("Restart required to apply the verified changes.", systemImage: "restart.circle.fill")
                        .foregroundStyle(.orange).fontWeight(.medium)
                }
                if model.hasNews && model.page != .software {
                    Button { model.select(.software) } label: {
                        HStack {
                            Label(model.newerApp ? "A new Pectin Manager version is available" : "A kernel and Metal update is available",
                                  systemImage: "arrow.down.circle.fill")
                            Spacer()
                            Text("Review").fontWeight(.medium)
                            Image(systemName: "chevron.right").font(.caption)
                        }.padding(12).background(Color.accentColor.opacity(0.12), in: RoundedRectangle(cornerRadius: 10))
                    }.buttonStyle(.plain).disabled(model.busy)
                }
                if let error = model.problem {
                    HStack(alignment: .top) {
                        Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.orange)
                        Text(error).lineLimit(4).textSelection(.enabled).frame(maxWidth: .infinity, alignment: .leading)
                        Button { model.problem = nil } label: { Image(systemName: "xmark") }.buttonStyle(.plain)
                    }
                    .padding(12).background(Color.orange.opacity(0.11), in: RoundedRectangle(cornerRadius: 10))
                }
                if model.page == .config {
                    ConfigurationView(model: model)
                } else {
                    ScrollView {
                        VStack(alignment: .leading, spacing: 18) {
                            content
                        }.frame(maxWidth: .infinity).padding(.bottom, 12)
                    }
                    .scrollIndicators(.automatic)
                }
            }
            .padding(.horizontal, 26).padding(.top, 22).padding(.bottom, 16)
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
            .background(scheme == .dark ? Color(white: 0.087) : Color(white: 0.97))
        }
        .frame(minWidth: 815, minHeight: 554)
        .preferredColorScheme(appearance == "System" ? nil : appearance == "Light" ? .light : .dark)
        .alert("Save \(model.document?.file.rawValue ?? "changes") to BOOT?", isPresented: $model.confirmSave) {
            Button("Cancel", role: .cancel) {}
            Button("Save") { model.save() }
        } message: {
            Text(model.board.simulated ? "Only the simulated folder will change." :
                    "Manager will back up the original file. Restart to apply your changes. Incorrect settings can prevent startup.")
        }
        .alert("Discard unsaved changes?", isPresented: $model.discard) {
            Button("Cancel", role: .cancel) {}
            Button("Discard", role: .destructive) { model.discardDraft() }
        }
    }

    private var sidebar: some View {
        VStack(alignment: .leading, spacing: 4) {
            if let logo = Bundle.main.url(forResource: scheme == .dark ? "pectin-white" : "pectin-black",
                                          withExtension: "png"), let image = NSImage(contentsOf: logo) {
                Image(nsImage: image).resizable().scaledToFit().frame(width: 106, height: 40)
                    .padding(.leading, 13).padding(.vertical, 10).accessibilityLabel("Pectin")
            } else {
                Text("Pectin").font(.title.bold()).padding(12)
            }
            ForEach(Page.allCases) { page in
                if page == .hardware || page == .boot { Divider().padding(.vertical, 7).padding(.horizontal, 8) }
                Button { model.select(page) } label: {
                    HStack(spacing: 10) {
                        Image(systemName: page.symbol).frame(width: 18)
                        Text(page.rawValue).fontWeight(page == model.page ? .semibold : .regular).lineLimit(1)
                        Spacer(minLength: 0)
                        if page == .software && model.hasNews {
                            Circle().fill(Color.accentColor).frame(width: 8, height: 8).accessibilityLabel("Update available")
                        }
                    }
                    .padding(.horizontal, 12).frame(height: 38)
                    .background(page == model.page ? Color.accentColor.opacity(0.20) : .clear,
                                in: RoundedRectangle(cornerRadius: 9))
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain).disabled(model.busy)
                .accessibilityAddTraits(page == model.page ? .isSelected : [])
            }
            Spacer()
            if model.board.simulated {
                Label("Simulation", systemImage: "macwindow").foregroundStyle(.orange)
                    .padding(.horizontal, 13).padding(.vertical, 10)
            }
        }.padding(10).frame(width: 218)
            .background(scheme == .dark ? Color(white: 0.063) : Color(white: 0.93))
    }

    @ViewBuilder private var content: some View {
        switch model.page {
        case .overview: Overview(model: model)
        case .boot: BootView(model: model)
        case .software: UpdateView(model: model)
        case .backups:
            SavedPairs(model: model)
            HStack {
                Text("Original BOOT settings").foregroundStyle(.secondary)
                Spacer()
                if !model.mounted { MountButton(model: model) }
            }
            if model.savedFiles.isEmpty {
                EmptyState(symbol: "clock.arrow.circlepath", title: "No saved copies", detail: "Saving a change creates a copy here.")
            } else {
                Card {
                    ForEach(model.savedFiles, id: \.self) { url in
                        HStack {
                            VStack(alignment: .leading, spacing: 3) {
                                Label(url.lastPathComponent.hasSuffix("cmdline.txt") ? "cmdline.txt" : "config.txt",
                                      systemImage: "doc.text").fontWeight(.medium)
                                Text(String(url.lastPathComponent.prefix(10)) + " " +
                                     String(url.lastPathComponent.dropFirst(11).prefix(8)).replacingOccurrences(of: "-", with: ":") + " UTC")
                                    .font(.callout).foregroundStyle(.secondary).help(url.lastPathComponent)
                            }
                            Spacer()
                            Button("Show in Finder") { NSWorkspace.shared.activateFileViewerSelecting([url]) }
                            Button("Restore…") { model.previewBackup(url) }.disabled(!model.mounted || model.busy)
                        }
                    }
                }
            }
        case .hardware:
            Card {
                Row(title: "Model", value: model.board.model)
                Divider()
                Row(title: "Processor", value: model.board.chip)
                Divider()
                Row(title: "Memory", value: model.board.memory)
                Divider()
                Row(title: "Architecture", value: model.board.arch)
                Divider()
                Row(title: "Bootloader", value: model.board.firmware)
            }
        case .diagnostics:
            Card {
                Text(model.summary).font(.system(.body, design: .monospaced)).lineSpacing(6).textSelection(.enabled)
                Button("Copy Summary") {
                    NSPasteboard.general.clearContents()
                    NSPasteboard.general.setString(model.summary, forType: .string)
                }
            }
        case .settings:
            UpdateSettings(model: model)
            Card {
                HStack {
                    Label("Appearance", systemImage: "circle.lefthalf.filled")
                    Spacer()
                    Picker("Appearance", selection: $appearance) {
                        ForEach(["System", "Light", "Dark"], id: \.self) { Text($0) }
                    }.labelsHidden().pickerStyle(.segmented).frame(width: 230)
                }
                Divider()
                Row(title: "Environment", value: model.board.simulated ? "Simulation" : "Native")
                Divider()
                Row(title: "Pectin Manager", value: "\(Manager.version) · \(Manager.channel)")
            }
        case .config: EmptyView()
        }
    }
}

struct Card<Content: View>: View {
    @Environment(\.colorScheme) var scheme
    @ViewBuilder let content: Content
    var body: some View {
        VStack(alignment: .leading, spacing: 13) { content }
            .padding(18).frame(maxWidth: .infinity, alignment: .leading)
            .background(scheme == .dark ? Color(white: 0.135) : .white, in: RoundedRectangle(cornerRadius: 14))
            .overlay(RoundedRectangle(cornerRadius: 14).stroke(Color.primary.opacity(0.065)))
            .padding(1)
    }
}

struct Row: View {
    let title: String
    let value: String
    var body: some View {
        HStack(alignment: .firstTextBaseline) {
            Text(title).foregroundStyle(.secondary)
            Spacer(minLength: 20)
            Text(value).fontWeight(.medium).multilineTextAlignment(.trailing).textSelection(.enabled)
        }
    }
}

struct EmptyState: View {
    let symbol: String
    let title: String
    let detail: String
    var body: some View {
        VStack(spacing: 10) {
            Image(systemName: symbol).font(.system(size: 36)).foregroundStyle(.secondary)
            Text(title).font(.title3.bold())
            Text(detail).foregroundStyle(.secondary)
        }.frame(maxWidth: .infinity).padding(.vertical, 45)
    }
}
