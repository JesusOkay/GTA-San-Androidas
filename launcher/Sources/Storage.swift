import AppKit
import Foundation

struct StorageItem: Identifiable, Equatable {
    enum Kind: String {
        case game, converted, scratch, saves, settings, logs, app
    }

    var kind: Kind
    var title: String
    var detail: String
    var url: URL
    var size: Int64?
    var exists: Bool

    var id: String { kind.rawValue }
}

func allocatedSize(_ url: URL) -> Int64 {
    let keys: Set<URLResourceKey> = [.totalFileAllocatedSizeKey, .fileAllocatedSizeKey, .isDirectoryKey]
    var isDirectory: ObjCBool = false
    guard FileManager.default.fileExists(atPath: url.path, isDirectory: &isDirectory) else { return 0 }
    if !isDirectory.boolValue {
        let values = try? url.resourceValues(forKeys: keys)
        return Int64(values?.totalFileAllocatedSize ?? values?.fileAllocatedSize ?? 0)
    }
    guard let walker = FileManager.default.enumerator(at: url, includingPropertiesForKeys: Array(keys)) else { return 0 }
    var total: Int64 = 0
    for case let file as URL in walker {
        let values = try? file.resourceValues(forKeys: keys)
        if values?.isDirectory == true { continue }
        total += Int64(values?.totalFileAllocatedSize ?? values?.fileAllocatedSize ?? 0)
    }
    return total
}

@MainActor
final class StorageModel: ObservableObject {
    @Published var items: [StorageItem] = []
    @Published var freeSpace: Int64?
    @Published var measuring = false

    func measure(gamePath: String) {
        measuring = true
        Task.detached {
            let entries: [(StorageItem.Kind, String, String, URL)] = [
                (.game, "Game files", "Your GTA San Andreas folder. MacAndreas only reads it.",
                 URL(fileURLWithPath: gamePath.isEmpty ? "/nonexistent" : gamePath)),
                (.converted, "Converted game", "The game library made by the conversion.", Paths.build),
                (.scratch, "Conversion scratch", "Intermediate files; removed when a conversion finishes.", Paths.shards),
                (.saves, "Saves and game settings", "Save games and gta_sa.set.", Paths.documents),
                (.settings, "Launcher settings", "launcher.json and mods.conf.", Paths.support),
                (.logs, "Logs", "Logs of conversions and game sessions.", Paths.logs),
                (.app, "MacAndreas.app", "The app, converter and runtime.", Bundle.main.bundleURL),
            ]
            var items: [StorageItem] = []
            for (kind, title, detail, url) in entries {
                let exists = Paths.exists(url)
                var size: Int64? = exists ? allocatedSize(url) : nil
                if kind == .converted, let total = size {
                    size = total - allocatedSize(Paths.shards)
                }
                if kind == .settings {
                    size = allocatedSize(Paths.config) + allocatedSize(Paths.modSettings)
                }
                if kind == .scratch, !exists { continue }
                items.append(StorageItem(kind: kind, title: title, detail: detail,
                                         url: kind == .settings ? Paths.config : url, size: size, exists: exists))
            }
            let free = MacAndreas.freeSpace(near: Paths.support)
            let measured = items
            await MainActor.run {
                self.items = measured
                self.freeSpace = free
                self.measuring = false
            }
        }
    }

    static func reveal(_ url: URL) {
        if Paths.exists(url) {
            NSWorkspace.shared.activateFileViewerSelecting([url])
        } else {
            NSWorkspace.shared.open(url.deletingLastPathComponent())
        }
    }

    static func freeUpSpace() {
        try? FileManager.default.removeItem(at: Paths.shards)
        for leftover in ["functable.o", "libSystem.tbd", "tso.txt", "unresolved_jumps.txt"] {
            try? FileManager.default.removeItem(at: Paths.build.appendingPathComponent(leftover))
        }
    }

    static func removeConvertedGame() {
        try? FileManager.default.removeItem(at: Paths.build)
    }

    static func removeEverything(includingSaves: Bool) {
        let fm = FileManager.default
        let entries = (try? fm.contentsOfDirectory(at: Paths.support, includingPropertiesForKeys: nil)) ?? []
        for url in entries where includingSaves || url.lastPathComponent != Paths.documents.lastPathComponent {
            try? fm.removeItem(at: url)
        }
        try? fm.removeItem(at: Paths.logs)
    }
}
