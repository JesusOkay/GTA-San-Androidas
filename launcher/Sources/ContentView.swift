import SwiftUI
import UniformTypeIdentifiers

struct ContentView: View {
    @ObservedObject var model: LauncherModel

    var body: some View {
        NavigationSplitView {
            List(Screen.allCases, selection: Binding(get: { model.screen }, set: { if let s = $0 { model.screen = s } })) { screen in
                Label(screen.title, systemImage: screen.symbol)
                    .badge(badge(for: screen))
                    .tag(screen)
            }
            .navigationSplitViewColumnWidth(min: 160, ideal: 180)
        } detail: {
            switch model.screen {
            case .play: PlayView(model: model)
            case .settings: SettingsView(model: model)
            case .storage: StorageView(model: model)
            case .logs: LogsView(model: model)
            case .updates: UpdatesView(updates: model.updates)
            }
        }
        .frame(minWidth: 760, minHeight: 560)
        .onChange(of: model.config) { model.save() }
        .onChange(of: model.modValues) { model.saveModSettings() }
        .onAppear {
            model.start()
            model.updates.checkIfDue()
        }
        .onReceive(NotificationCenter.default.publisher(for: .showUpdates)) { _ in model.screen = .updates }
    }

    private func badge(for screen: Screen) -> Text? {
        switch screen {
        case .play:
            if model.converting { return Text("…") }
            if model.verify?.supported == false || model.verifyError != nil || !model.gameDataMissing.isEmpty { return Text("!") }
            return nil
        case .updates:
            return model.updates.newer ? Text("New") : nil
        default:
            return nil
        }
    }
}

struct PlayView: View {
    @ObservedObject var model: LauncherModel
    @ObservedObject var updates: UpdateChecker
    @State private var dropTargeted = false

    init(model: LauncherModel) {
        self.model = model
        updates = model.updates
    }

    var body: some View {
        Form {
            if updates.newer, let latest = updates.latest {
                Section {
                    HStack {
                        Label("MacAndreas \(latest.version?.description ?? latest.tag_name) is available on GitHub.",
                              systemImage: "arrow.down.circle.fill")
                        Spacer()
                        Button("Details") { model.screen = .updates }
                        Button("Download") { updates.download() }
                    }
                }
            }
            Section("Game files") {
                HStack(alignment: .firstTextBaseline) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(model.config.gamePath.isEmpty ? "No folder chosen" : model.config.gamePath)
                            .lineLimit(1)
                            .truncationMode(.middle)
                            .foregroundStyle(model.config.gamePath.isEmpty ? .secondary : .primary)
                            .textSelection(.enabled)
                        Text("Drop your GTA San Andreas folder here, or choose it. MacAndreas only reads it.")
                            .font(.caption).foregroundStyle(.secondary)
                    }
                    Spacer()
                    if !model.config.gamePath.isEmpty {
                        Button("Show in Finder") { StorageModel.reveal(URL(fileURLWithPath: model.config.gamePath)) }
                    }
                    Button("Choose…") { model.chooseGame() }
                        .disabled(model.busy)
                }
                if let v = model.verify {
                    Label(v.supported ? "gta_sa.exe \(v.build), verified" : v.message,
                          systemImage: v.supported ? "checkmark.seal.fill" : "xmark.octagon.fill")
                        .foregroundStyle(v.supported ? .green : .red)
                        .textSelection(.enabled)
                    if !v.supported {
                        Text("MacAndreas needs the original 1.0 US gta_sa.exe (14,383,616 bytes). Steam and other later versions have to be downgraded to 1.0 first.")
                            .font(.caption).foregroundStyle(.secondary)
                    }
                } else if let e = model.verifyError {
                    Label(e, systemImage: "xmark.octagon.fill").foregroundStyle(.red)
                }
                if !model.gameDataMissing.isEmpty {
                    Label("Missing from the game folder: \(model.gameDataMissing.joined(separator: ", "))",
                          systemImage: "exclamationmark.triangle.fill")
                        .foregroundStyle(.orange)
                }
            }
            .listRowBackground(dropTargeted ? Color.accentColor.opacity(0.15) : nil)
            Section("Conversion") {
                switch model.conversion {
                case .upToDate:
                    Label("Converted and up to date", systemImage: "checkmark.circle.fill").foregroundStyle(.green)
                case .needed(let why):
                    Text(why).foregroundStyle(.secondary)
                case .unavailable(let why):
                    Text(why).foregroundStyle(.secondary)
                }
                if model.converting || !model.phase.isEmpty {
                    VStack(alignment: .leading, spacing: 4) {
                        if let f = model.fraction {
                            ProgressView(value: f) { Text(model.phase) }
                        } else {
                            ProgressView { Text(model.phase) }
                        }
                        Text(model.lastLine).font(.caption).foregroundStyle(.secondary).lineLimit(1)
                    }
                }
                if let error = model.conversionError {
                    Label(error, systemImage: "xmark.octagon.fill").foregroundStyle(.red).textSelection(.enabled)
                    Button("Open Logs") { model.screen = .logs }
                }
                HStack {
                    if model.converting {
                        Button("Cancel") { model.cancelConversion() }
                    } else {
                        Button("Convert") { model.convert() }
                            .disabled(!model.canConvert)
                    }
                    Text("Takes 10 to 25 minutes, uses every core and needs about 1.5 GB free while it runs.")
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
            Section {
                HStack {
                    Button("Play") { model.play() }
                        .keyboardShortcut(.defaultAction)
                        .controlSize(.large)
                        .disabled(!model.canPlay)
                    Spacer()
                }
                if !model.status.isEmpty {
                    Text(model.status).font(.caption).foregroundStyle(.secondary).textSelection(.enabled)
                }
            }
        }
        .formStyle(.grouped)
        .navigationTitle("Play")
        .dropDestination(for: URL.self) { urls, _ in
            guard !model.busy, let url = urls.first else { return false }
            model.useGame(url)
            return true
        } isTargeted: { dropTargeted = $0 }
    }
}

struct SettingsView: View {
    @ObservedObject var model: LauncherModel
    @State private var aspect = "All"

    var body: some View {
        Form {
            Section("Display") {
                Picker("Display", selection: $model.config.display) {
                    ForEach(model.displays) { d in
                        Text("\(d.name) (\(d.width)×\(d.height))").tag(d.id)
                    }
                }
                Picker("Mode", selection: $model.config.windowMode) {
                    ForEach(WindowMode.allCases) { m in Text(m.title).tag(m) }
                }
                Picker("Aspect ratio", selection: $aspect) {
                    ForEach(aspects, id: \.self) { Text($0) }
                }
                Picker("Resolution", selection: resolutionBinding) {
                    ForEach(filteredResolutions) { r in Text("\(r.width)×\(r.height) (\(r.aspect))").tag(r) }
                }
                Toggle("Skip intro movies", isOn: $model.config.skipIntro)
                Text("A resolution saved in the game's own settings takes precedence.")
                    .font(.caption).foregroundStyle(.secondary)
            }
            ForEach(modGroups, id: \.mod) { group in
                Section(modTitle(group.mod)) {
                    ForEach(group.specs) { spec in
                        ModSettingRow(spec: spec, value: model.modBinding(spec))
                    }
                    if group.mod == modGroups.last?.mod {
                        Text("These replace the mods' own settings files and take effect the next time the game starts.")
                            .font(.caption).foregroundStyle(.secondary)
                    }
                }
            }
        }
        .formStyle(.grouped)
        .navigationTitle("Settings")
    }

    private var modGroups: [(mod: String, specs: [ModSettingSpec])] {
        var order: [String] = []
        var groups: [String: [ModSettingSpec]] = [:]
        for spec in model.modSpecs {
            if groups[spec.mod] == nil { order.append(spec.mod) }
            groups[spec.mod, default: []].append(spec)
        }
        return order.map { ($0, groups[$0] ?? []) }
    }

    private func modTitle(_ mod: String) -> String {
        switch mod {
        case "silentpatch": return "SilentPatch"
        case "widescreen": return "Widescreen Fix"
        case "project2dfx": return "Project2DFX"
        case "trainer": return "Trainer"
        default: return mod
        }
    }

    private var allResolutions: [Resolution] { resolutions(for: model.selectedDisplay) }
    private var aspects: [String] { ["All"] + Array(Set(allResolutions.map(\.aspect))).sorted() }
    private var filteredResolutions: [Resolution] {
        var list = aspect == "All" ? allResolutions : allResolutions.filter { $0.aspect == aspect }
        let current = Resolution(width: model.config.width, height: model.config.height)
        if !list.contains(current) { list.append(current) }
        return list
    }
    private var resolutionBinding: Binding<Resolution> {
        Binding(get: { Resolution(width: model.config.width, height: model.config.height) },
                set: { model.config.width = $0.width; model.config.height = $0.height })
    }
}

struct ModSettingRow: View {
    let spec: ModSettingSpec
    @Binding var value: String

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            switch spec.kind {
            case .bool:
                Toggle(spec.title, isOn: Binding(get: { value == "true" }, set: { value = $0 ? "true" : "false" }))
            case let .choice(choices):
                Picker(spec.title, selection: $value) {
                    ForEach(choices, id: \.self) { Text($0.capitalized).tag($0) }
                }
            case let .int(min, max):
                Stepper("\(spec.title): \(value)", value: Binding(get: { Int(value) ?? 0 }, set: { value = String($0) }),
                        in: min...max)
            case let .number(min, max, step):
                Stepper("\(spec.title): \(value)",
                        value: Binding(get: { Double(value) ?? min },
                                       set: { value = ModSettingSpec.format(($0 / step).rounded() * step) }),
                        in: min...max, step: step)
            }
            if !spec.notes.isEmpty {
                Text(spec.notes).font(.caption).foregroundStyle(.secondary)
            }
        }
    }
}
