import Combine
import PreferencePanes
import SwiftUI

@MainActor
final class Model: ObservableObject {
    @Published var config = Config.load() ?? Config()
    @Published var telemetry = Telemetry.read()
    @Published var editingNight: Bool
    @Published var error: String?

    init() {
        let c = Config.load() ?? Config()
        editingNight = c.isNight(hour: Calendar.current.component(.hour, from: Date()))
    }

    var firmware: Curve { telemetry.firmware ?? parseCurve("55:75,65:110,72:160,78:255")! }
    var stored: Curve { editingNight ? config.night : config.day }
    var shown: Curve { stored.isEmpty ? firmware : stored }

    func set(_ curve: Curve) {
        if editingNight { config.night = curve } else { config.day = curve }
    }

    func move(_ i: Int, temp: Int, level: Int) {
        var c = shown.map { Point(temp: $0.temp, level: $0.level == 0 ? 0 : max($0.level, Limits.minSpin)) }
        let low = i > 0 ? c[i - 1].temp + 1 : Limits.temps.lowerBound
        let high = i < 3 ? c[i + 1].temp - 1 : Limits.temps.upperBound
        c[i].temp = min(max(temp, low), high)
        var l = level < 40 ? 0 : min(max(level, Limits.minSpin), 255)
        if i > 0 { l = max(l, c[i - 1].level) }
        if i < 3 { l = min(l, c[i + 1].level) }
        c[i].level = l
        set(c)
    }

    func save() {
        do {
            try config.save()
            error = nil
        } catch {
            self.error = "Couldn’t save the settings: \(error.localizedDescription)"
        }
    }
}

struct Graph: View {
    @ObservedObject var model: Model
    let tint: Color

    private let temps = 30.0...85.0

    var body: some View {
        GeometryReader { geo in
            let w = geo.size.width - 44, h = geo.size.height - 26
            let x = { (t: Double) in 36 + (t - temps.lowerBound) / (temps.upperBound - temps.lowerBound) * w }
            let y = { (l: Double) in 6 + (1 - l / 255) * h }
            ZStack {
                Canvas { g, _ in
                    for percent in stride(from: 0, through: 100, by: 25) {
                        let py = y(Double(percent) * 2.55)
                        g.stroke(Path { $0.move(to: .init(x: 36, y: py)); $0.addLine(to: .init(x: 36 + w, y: py)) },
                                 with: .color(.secondary.opacity(0.18)))
                        g.draw(Text("\(percent)%").font(.caption2).foregroundStyle(.secondary),
                               at: .init(x: 30, y: py), anchor: .trailing)
                    }
                    for t in stride(from: 30, through: 80, by: 10) {
                        g.draw(Text("\(t)°").font(.caption2).foregroundStyle(.secondary),
                               at: .init(x: x(Double(t)), y: h + 18))
                    }
                    // Safety rise: the kernel never cools less than this.
                    var guardArea = Path()
                    guardArea.move(to: .init(x: x(76), y: y(0)))
                    guardArea.addLine(to: .init(x: x(82), y: y(255)))
                    guardArea.addLine(to: .init(x: x(85), y: y(255)))
                    guardArea.addLine(to: .init(x: x(85), y: y(0)))
                    guardArea.closeSubpath()
                    g.fill(guardArea, with: .color(.red.opacity(0.10)))

                    var line = Path()
                    var level = 0.0
                    line.move(to: .init(x: x(30), y: y(0)))
                    for p in model.shown {
                        line.addLine(to: .init(x: x(Double(p.temp)), y: y(level)))
                        level = Double(p.level)
                        line.addLine(to: .init(x: x(Double(p.temp)), y: y(level)))
                    }
                    line.addLine(to: .init(x: x(85), y: y(level)))
                    var area = line
                    area.addLine(to: .init(x: x(85), y: y(0)))
                    area.closeSubpath()
                    g.fill(area, with: .linearGradient(Gradient(colors: [tint.opacity(0.35), tint.opacity(0.03)]),
                                                       startPoint: .init(x: 0, y: 0), endPoint: .init(x: 0, y: h)))
                    g.stroke(line, with: .color(tint), style: .init(lineWidth: 2.5, lineJoin: .round))

                    if let t = model.telemetry.temp, let l = model.telemetry.level {
                        let px = x(min(max(t, 30), 85))
                        g.stroke(Path { $0.move(to: .init(x: px, y: 6)); $0.addLine(to: .init(x: px, y: h + 6)) },
                                 with: .color(.primary.opacity(0.35)), style: .init(lineWidth: 1, dash: [3, 3]))
                        g.fill(Path(ellipseIn: .init(x: px - 4, y: y(Double(l)) - 4, width: 8, height: 8)),
                               with: .color(.primary))
                    }
                }
                ForEach(Array(model.shown.enumerated()), id: \.offset) { i, p in
                    Circle()
                        .fill(Color(nsColor: .controlBackgroundColor))
                        .overlay(Circle().strokeBorder(tint, lineWidth: 3))
                        .frame(width: 16, height: 16)
                        .shadow(radius: 1.5, y: 1)
                        .frame(width: 28, height: 28)
                        .contentShape(Circle())
                        .position(x: x(Double(p.temp)), y: y(Double(p.level)))
                        .gesture(DragGesture(minimumDistance: 1, coordinateSpace: .named("graph"))
                            .onChanged { d in
                                let t = temps.lowerBound + (d.location.x - 36) / w * (temps.upperBound - temps.lowerBound)
                                let l = (1 - (d.location.y - 6) / h) * 255
                                model.move(i, temp: Int(t.rounded()), level: Int(l.rounded()))
                            }
                            .onEnded { _ in model.save() })
                        .help("\(p.temp) °C → \(p.level * 100 / 255)%")
                }
            }
            .coordinateSpace(name: "graph")
        }
    }
}

struct Stat: View {
    let title: String, value: String, symbol: String
    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Label(title, systemImage: symbol).font(.caption).foregroundStyle(.secondary)
            Text(value).font(.system(size: 20, weight: .semibold, design: .rounded)).monospacedDigit()
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.horizontal, 12)
        .padding(.vertical, 8)
        .background(.quaternary.opacity(0.5), in: RoundedRectangle(cornerRadius: 10))
    }
}

struct PaneView: View {
    @StateObject var model = Model()
    private let timer = Timer.publish(every: 1, on: .main, in: .common).autoconnect()

    var tint: Color { model.editingNight ? .indigo : .orange }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 10) {
                Stat(title: "Processor", value: model.telemetry.temp.map { "\(Int($0.rounded())) °C" } ?? "—", symbol: "thermometer.medium")
                Stat(title: "Fan", value: model.telemetry.rpm.map { "\($0) rpm" } ?? "—", symbol: "fan")
                Stat(title: "Power", value: model.telemetry.level.map { "\($0 * 100 / 255)%" } ?? "—", symbol: "gauge.with.dots.needle.50percent")
            }
            if !model.telemetry.supported {
                Label("This kernel doesn’t accept a custom curve. The standard one is shown and changes won’t apply.",
                      systemImage: "exclamationmark.triangle.fill")
                    .font(.callout).foregroundStyle(.orange)
            }
            Picker("", selection: $model.editingNight) {
                Label("Day", systemImage: "sun.max").tag(false)
                Label("Night", systemImage: "moon.stars").tag(true)
            }
            .pickerStyle(.segmented).labelsHidden()
            Graph(model: model, tint: tint).frame(height: 180)
            HStack {
                Text("Drag the points. The red zone is overheat protection and is always on.")
                    .font(.caption).foregroundStyle(.secondary)
                Spacer()
                Menu("Presets") {
                    Button("Raspberry Pi Default") { model.set([]); model.save() }
                    Button("Quiet") { model.set(Config.quiet); model.save() }
                    Button("Cool") { model.set(parseCurve("45:90,55:140,65:200,72:255")!); model.save() }
                }
                .fixedSize()
            }
            Divider()
            HStack {
                Toggle("Night schedule", isOn: $model.config.schedule).toggleStyle(.switch)
                Spacer()
                Group {
                    hours("From", $model.config.from)
                    hours("to", $model.config.to)
                }
                .disabled(!model.config.schedule)
            }
            if let error = model.error {
                Text(error).font(.callout).foregroundStyle(.red)
            }
        }
        .padding(16)
        .frame(width: 660)
        .onReceive(timer) { _ in model.telemetry = Telemetry.read() }
        .onChange(of: model.config.schedule) { model.save() }
        .onChange(of: model.config.from) { model.save() }
        .onChange(of: model.config.to) { model.save() }
    }

    private func hours(_ title: String, _ value: Binding<Int>) -> some View {
        Picker(title, selection: value) {
            ForEach(0..<24, id: \.self) { Text(String(format: "%02d:00", $0)).tag($0) }
        }
        .fixedSize()
    }
}

@objc(PectinFanPane)
final class PectinFanPane: NSPreferencePane {
    override func loadMainView() -> NSView {
        let natural = NSHostingView(rootView: PaneView()).fittingSize
        // System Settings turns the pane's height into the window's, so stay short
        // and scroll on screens that can't fit even that.
        let view = NSHostingView(rootView: ScrollView { PaneView() }.scrollBounceBehavior(.basedOnSize))
        view.sizingOptions = []
        view.frame = NSRect(x: 0, y: 0, width: natural.width, height: natural.height)
        mainView = view
        return view
    }
}
