import AppKit
import Foundation
import UserNotifications

struct SemVer: Comparable, CustomStringConvertible {
    var numbers: [Int]
    var pre: [String]

    init?(_ text: String) {
        var s = Substring(text.trimmingCharacters(in: .whitespaces))
        if s.first == "v" || s.first == "V" { s = s.dropFirst() }
        let main = s.split(separator: "-", maxSplits: 1, omittingEmptySubsequences: false)
        let parts = main[0].split(separator: ".").map { Int($0) }
        guard parts.count == 3, parts.allSatisfy({ $0 != nil }) else { return nil }
        numbers = parts.compactMap { $0 }
        pre = main.count > 1 ? main[1].split(separator: ".").map(String.init) : []
    }

    var description: String { numbers.map(String.init).joined(separator: ".") + (pre.isEmpty ? "" : "-" + pre.joined(separator: ".")) }
    var isPrerelease: Bool { !pre.isEmpty }

    static func < (a: SemVer, b: SemVer) -> Bool {
        if a.numbers != b.numbers { return a.numbers.lexicographicallyPrecedes(b.numbers) }
        if a.pre.isEmpty != b.pre.isEmpty { return !a.pre.isEmpty }
        for (x, y) in zip(a.pre, b.pre) where x != y {
            switch (Int(x), Int(y)) {
            case let (i?, j?): return i < j
            case (.some, nil): return true
            case (nil, .some): return false
            default: return x < y
            }
        }
        return a.pre.count < b.pre.count
    }

    static func == (a: SemVer, b: SemVer) -> Bool { a.numbers == b.numbers && a.pre == b.pre }
}

struct GitHubRelease: Codable, Equatable {
    struct Asset: Codable, Equatable {
        var name: String
        var browser_download_url: String
        var size: Int
    }

    var tag_name: String
    var name: String?
    var body: String?
    var html_url: String
    var draft: Bool
    var prerelease: Bool
    var published_at: String?
    var assets: [Asset]

    var version: SemVer? { SemVer(tag_name) }
    var download: URL? {
        let asset = assets.first { $0.name == "MacAndreas.zip" } ?? assets.first { $0.name.hasSuffix(".zip") }
        return URL(string: asset?.browser_download_url ?? html_url)
    }
    var publishedDate: Date? { published_at.flatMap { ISO8601DateFormatter().date(from: $0) } }
}

extension Notification.Name {
    static let showUpdates = Notification.Name("MacAndreasShowUpdates")
}

@MainActor
final class UpdateChecker: ObservableObject {
    @Published var latest: GitHubRelease?
    @Published var checking = false
    @Published var problem: String?
    @Published var lastChecked: Date?
    @Published var automaticChecks: Bool {
        didSet { defaults.set(automaticChecks, forKey: Keys.automatic) }
    }

    private let defaults = UserDefaults.standard
    private enum Keys {
        static let automatic = "checkForUpdates"
        static let lastChecked = "lastUpdateCheck"
        static let etag = "releasesETag"
        static let notified = "notifiedRelease"
    }
    static let interval: TimeInterval = 24 * 60 * 60

    init() {
        automaticChecks = defaults.object(forKey: Keys.automatic) as? Bool ?? true
        lastChecked = defaults.object(forKey: Keys.lastChecked) as? Date
        latest = Self.newest(in: Self.cachedReleases(), current: Self.currentVersion)
    }

    static var repo: String {
        Bundle.main.object(forInfoDictionaryKey: "MacAndreasReleasesRepo") as? String ?? "chocoguy/MacAndreas"
    }
    static var currentVersion: SemVer? {
        SemVer(Bundle.main.object(forInfoDictionaryKey: "MacAndreasVersion") as? String ?? AppInfo.version)
    }
    static var releasesPage: URL { URL(string: "https://github.com/\(repo)/releases")! }

    var newer: Bool {
        guard let v = latest?.version, let current = Self.currentVersion else { return false }
        return v > current
    }

    func checkIfDue() {
        guard automaticChecks else { return }
        if let last = lastChecked, Date().timeIntervalSince(last) < Self.interval { return }
        Task { await check(userInitiated: false) }
    }

    func check(userInitiated: Bool) async {
        guard !checking else { return }
        checking = true
        problem = nil
        defer { checking = false }
        do {
            let releases = try await fetch()
            lastChecked = Date()
            defaults.set(lastChecked, forKey: Keys.lastChecked)
            latest = Self.newest(in: releases, current: Self.currentVersion)
            if newer, let latest, defaults.string(forKey: Keys.notified) != latest.tag_name {
                defaults.set(latest.tag_name, forKey: Keys.notified)
                notify(latest)
            }
        } catch {
            problem = String(describing: error)
        }
    }

    func download() {
        NSWorkspace.shared.open(latest?.download ?? Self.releasesPage)
    }

    private static var cacheFile: URL { Paths.support.appendingPathComponent("releases.json") }

    private static func cachedReleases() -> [GitHubRelease] {
        guard let data = try? Data(contentsOf: cacheFile) else { return [] }
        return (try? JSONDecoder().decode([GitHubRelease].self, from: data)) ?? []
    }

    static func newest(in releases: [GitHubRelease], current: SemVer?) -> GitHubRelease? {
        let allowPre = current?.isPrerelease ?? false
        return releases
            .filter { !$0.draft && $0.version != nil && (allowPre || !$0.prerelease) }
            .max { $0.version! < $1.version! }
    }

    private func fetch() async throws -> [GitHubRelease] {
        var request = URLRequest(url: URL(string: "https://api.github.com/repos/\(Self.repo)/releases?per_page=20")!)
        request.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        request.setValue("MacAndreas/\(AppInfo.version)", forHTTPHeaderField: "User-Agent")
        request.timeoutInterval = 20
        let cached = Self.cachedReleases()
        if !cached.isEmpty, let etag = defaults.string(forKey: Keys.etag) {
            request.setValue(etag, forHTTPHeaderField: "If-None-Match")
        }
        let (data, response) = try await URLSession.shared.data(for: request)
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        switch status {
        case 304:
            return cached
        case 200:
            let releases = try JSONDecoder().decode([GitHubRelease].self, from: data)
            try? FileManager.default.createDirectory(at: Paths.support, withIntermediateDirectories: true)
            try? data.write(to: Self.cacheFile, options: .atomic)
            defaults.set((response as? HTTPURLResponse)?.value(forHTTPHeaderField: "ETag"), forKey: Keys.etag)
            return releases
        case 403, 429:
            throw ToolError.failed("GitHub is limiting requests from this network right now. Try again later.")
        case 404:
            throw ToolError.failed("No releases were found on GitHub.")
        default:
            throw ToolError.failed("GitHub answered with status \(status).")
        }
    }

    private func notify(_ release: GitHubRelease) {
        let center = UNUserNotificationCenter.current()
        let title = "MacAndreas \(release.version?.description ?? release.tag_name) is available"
        let identifier = "update-\(release.tag_name)"
        Task {
            guard (try? await center.requestAuthorization(options: [.alert, .sound])) == true else { return }
            let content = UNMutableNotificationContent()
            content.title = title
            content.body = "Open MacAndreas to download it from GitHub."
            try? await center.add(UNNotificationRequest(identifier: identifier, content: content, trigger: nil))
        }
    }
}
