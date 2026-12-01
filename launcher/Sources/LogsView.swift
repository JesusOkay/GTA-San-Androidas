import AppKit
import SwiftUI
import UniformTypeIdentifiers

@MainActor
final class LogsModel: ObservableObject {
    @Published var files: [URL] = []
    @Published var selection: URL?
    @Published var text = ""
    @Published var notice = ""

    private var shownDate: Date?
    private var timer: Timer?

    static let shownBytes = 512 << 10

    func start(preferring preferred: URL?) {
        reload()
        if let preferred, files.contains(preferred) {
            selection = preferred
        } else if selection == nil || !files.contains(selection!) {
            selection = files.first
        }
        load(force: true)
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.tick() }
        }
    }

    func stop() {
        timer?.invalidate()
        timer = nil
    }

    func reload() {
        files = Paths.logFiles()
    }

    func select(_ url: URL?) {
        selection = url
        load(force: true)
    }

    private func tick() {
        let before = files
        reload()
        if selection == nil || before.first != files.first, before.first == selection {
            selection = files.first
            load(force: true)
            return
        }
        load(force: false)
    }

    private func load(force: Bool) {
        guard let selection else {
            text = ""
            shownDate = nil
            return
        }
        let date = Paths.modified(selection)
        if !force, date == shownDate { return }
        shownDate = date
        text = Diagnostics.readEnd(selection, bytes: Self.shownBytes) ?? ""
    }
}

struct LogsView: View {
    @ObservedObject var model: LauncherModel
    @StateObject private var logs = LogsModel()

    var body: some View {
        HStack(spacing: 0) {
            List(logs.files, id: \.self, selection: Binding(get: { logs.selection }, set: { logs.select($0) })) { url in
                VStack(alignment: .leading, spacing: 2) {
                    Text(kind(url))
                    Text(Paths.modified(url).formatted(date: .abbreviated, time: .standard))
                        .font(.caption).foregroundStyle(.secondary)
                }
                .tag(url)
            }
            .frame(width: 210)
            Divider()
            .overlay {
                if logs.files.isEmpty {
                    Text("No logs yet. Converting or playing writes one.")
                        .font(.caption).foregroundStyle(.secondary).multilineTextAlignment(.center).padding()
                }
            }
            VStack(spacing: 0) {
                ScrollViewReader { proxy in
                    ScrollView(.vertical) {
                        Text(logs.text.isEmpty ? " " : logs.text)
                            .font(.system(.caption, design: .monospaced))
                            .textSelection(.enabled)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(8)
                        Color.clear.frame(height: 1).id("end")
                    }
                    .onChange(of: logs.text) { proxy.scrollTo("end", anchor: .bottom) }
                    .onAppear { proxy.scrollTo("end", anchor: .bottom) }
                }
                Divider()
                HStack {
                    Button("Copy Diagnostics") { copyDiagnostics() }
                    Button("Export Bug Report…") { exportReport() }
                    Button("Show in Finder") { model.revealLogs() }
                    Spacer()
                    Text(logs.notice).font(.caption).foregroundStyle(.secondary)
                }
                .padding(8)
            }
            .frame(maxWidth: .infinity)
        }
        .navigationTitle("Logs")
        .onAppear { logs.start(preferring: model.lastLog) }
        .onDisappear { logs.stop() }
    }

    private func kind(_ url: URL) -> String {
        let name = url.deletingPathExtension().lastPathComponent
        if name.hasPrefix("sa-recomp") { return "Conversion" }
        if name.hasPrefix("sa-host") { return "Game session" }
        return name
    }

    private func copyDiagnostics() {
        let text = Diagnostics.clipboardText(summary: model.diagnosticsSummary(), log: logs.selection,
                                             gamePath: model.config.gamePath)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
        logs.notice = "Copied. Your home folder and game folder paths are left out."
    }

    private func exportReport() {
        let panel = NSSavePanel()
        let formatter = DateFormatter()
        formatter.dateFormat = "yyyy-MM-dd HH.mm"
        panel.nameFieldStringValue = "MacAndreas Bug Report \(formatter.string(from: Date())).zip"
        panel.allowedContentTypes = [.zip]
        panel.message = "The report holds the recent logs and a summary of your Mac and settings, with your home folder and game folder paths left out. It contains no game files."
        guard panel.runModal() == .OK, let url = panel.url else { return }
        var chosen = Array(Paths.logFiles().prefix(6))
        if let selected = logs.selection, !chosen.contains(selected) { chosen.append(selected) }
        do {
            try Diagnostics.exportReport(to: url, logs: chosen, summary: model.diagnosticsSummary(),
                                         gamePath: model.config.gamePath)
            logs.notice = "Saved \(url.lastPathComponent)."
            NSWorkspace.shared.activateFileViewerSelecting([url])
        } catch {
            logs.notice = "Export failed: \(error)"
        }
    }
}
