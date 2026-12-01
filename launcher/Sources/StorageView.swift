import SwiftUI

struct StorageView: View {
    @ObservedObject var model: LauncherModel
    @StateObject private var storage = StorageModel()
    @State private var confirmRemoveAll = false
    @State private var includeSaves = false
    @State private var confirmRemoveConverted = false

    var body: some View {
        Form {
            Section {
                LabeledContent("Free on this disk") {
                    Text(storage.freeSpace.map(format) ?? "unknown")
                }
                LabeledContent("Used by MacAndreas") {
                    Text(format(usedByMacAndreas))
                }
            }
            Section("Locations") {
                ForEach(storage.items) { item in
                    StorageRow(item: item)
                }
                if storage.measuring && storage.items.isEmpty {
                    ProgressView()
                }
            }
            Section("Clean up") {
                HStack {
                    Button("Free Up Space") {
                        StorageModel.freeUpSpace()
                        remeasure()
                    }
                    .disabled(model.busy)
                    Text("Removes leftover conversion files. Nothing you need is lost.")
                        .font(.caption).foregroundStyle(.secondary)
                }
                HStack {
                    Button("Remove Converted Game…") { confirmRemoveConverted = true }
                        .disabled(model.busy || !Paths.exists(Paths.build))
                    Text("The game has to be converted again before you can play.")
                        .font(.caption).foregroundStyle(.secondary)
                }
                HStack {
                    Button("Remove Everything…", role: .destructive) { confirmRemoveAll = true }
                        .disabled(model.busy)
                    Text("Removes the converted game, settings and logs. Your game folder is never touched.")
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
        }
        .formStyle(.grouped)
        .navigationTitle("Storage")
        .toolbar {
            Button { remeasure() } label: { Label("Refresh", systemImage: "arrow.clockwise") }
                .disabled(storage.measuring)
        }
        .onAppear { remeasure() }
        .onChange(of: model.converting) { remeasure() }
        .confirmationDialog("Remove the converted game?", isPresented: $confirmRemoveConverted) {
            Button("Remove", role: .destructive) {
                StorageModel.removeConvertedGame()
                model.refresh()
                remeasure()
            }
        } message: {
            Text("You can convert it again from the Play tab.")
        }
        .sheet(isPresented: $confirmRemoveAll) {
            VStack(alignment: .leading, spacing: 12) {
                Text("Remove everything MacAndreas stored?").font(.headline)
                Text("This removes the converted game, launcher and mod settings, and logs. Your GTA San Andreas folder is not touched.")
                    .fixedSize(horizontal: false, vertical: true)
                Toggle("Also remove save games and game settings", isOn: $includeSaves)
                HStack {
                    Spacer()
                    Button("Cancel") { confirmRemoveAll = false }
                        .keyboardShortcut(.cancelAction)
                    Button("Remove", role: .destructive) {
                        StorageModel.removeEverything(includingSaves: includeSaves)
                        includeSaves = false
                        confirmRemoveAll = false
                        model.resetAfterRemoval()
                        remeasure()
                    }
                }
            }
            .padding(20)
            .frame(width: 420)
        }
    }

    private var usedByMacAndreas: Int64 {
        storage.items.filter { $0.kind != .game }.compactMap(\.size).reduce(0, +)
    }

    private func remeasure() { storage.measure(gamePath: model.config.gamePath) }

    private func format(_ bytes: Int64) -> String { ByteCountFormatter.string(fromByteCount: bytes, countStyle: .file) }
}

struct StorageRow: View {
    let item: StorageItem

    var body: some View {
        HStack(alignment: .top) {
            VStack(alignment: .leading, spacing: 2) {
                Text(item.title)
                Text(item.detail).font(.caption).foregroundStyle(.secondary)
                Text(item.exists ? Diagnostics.scrub(item.url.path, gamePath: "") : "Not created yet")
                    .font(.caption.monospaced())
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                    .truncationMode(.middle)
                    .textSelection(.enabled)
            }
            Spacer()
            Text(item.size.map { ByteCountFormatter.string(fromByteCount: $0, countStyle: .file) } ?? "—")
                .monospacedDigit()
            Button {
                StorageModel.reveal(item.url)
            } label: {
                Image(systemName: "magnifyingglass")
            }
            .buttonStyle(.borderless)
            .help("Show in Finder")
            .disabled(!item.exists)
        }
    }
}
