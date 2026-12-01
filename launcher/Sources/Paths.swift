import Foundation

enum Paths {
    static var contents: URL { Bundle.main.bundleURL.appendingPathComponent("Contents") }
    static func tool(_ name: String) -> URL { contents.appendingPathComponent("MacOS/\(name)") }
    static func resource(_ path: String) -> URL { contents.appendingPathComponent("Resources/\(path)") }

    static var manifest: URL { resource("manifest") }
    static var analysis: URL { resource("analysis") }
    static var intrinsics: URL { resource("runtime/guest_intrinsics.bc") }
    static var modSettingsSchema: URL { resource("mods/settings.yaml") }

    static var home: URL { FileManager.default.homeDirectoryForCurrentUser }
    static var support: URL { home.appendingPathComponent("Library/Application Support/MacAndreas") }
    static var build: URL { support.appendingPathComponent("build") }
    static var shards: URL { build.appendingPathComponent("shards") }
    static var nativeLibrary: URL { build.appendingPathComponent("libgta_sa_native.dylib") }
    static var stamp: URL { build.appendingPathComponent("stamp.json") }
    static var documents: URL { support.appendingPathComponent("Documents") }
    static var config: URL { support.appendingPathComponent("launcher.json") }
    static var modSettings: URL { support.appendingPathComponent("mods.conf") }
    static var logs: URL { home.appendingPathComponent("Library/Logs/MacAndreas") }

    static let logsKept = 20

    static func exists(_ url: URL) -> Bool { FileManager.default.fileExists(atPath: url.path) }

    static func newLog(_ kind: String) throws -> URL {
        let fm = FileManager.default
        try fm.createDirectory(at: logs, withIntermediateDirectories: true)
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.dateFormat = "yyyy-MM-dd HH.mm.ss"
        let url = logs.appendingPathComponent("\(kind) \(formatter.string(from: Date())).log")
        fm.createFile(atPath: url.path, contents: nil)
        pruneLogs(kind)
        return url
    }

    static func logFiles() -> [URL] {
        let keys: [URLResourceKey] = [.contentModificationDateKey]
        let urls = (try? FileManager.default.contentsOfDirectory(at: logs, includingPropertiesForKeys: keys)) ?? []
        return urls.filter { $0.pathExtension == "log" }.sorted { modified($0) > modified($1) }
    }

    static func modified(_ url: URL) -> Date {
        (try? url.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate) ?? .distantPast
    }

    private static func pruneLogs(_ kind: String) {
        let matching = logFiles().filter { $0.lastPathComponent.hasPrefix(kind + " ") }
        for url in matching.dropFirst(logsKept) {
            try? FileManager.default.removeItem(at: url)
        }
    }
}
