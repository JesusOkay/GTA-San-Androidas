import Darwin
import Foundation

enum AppInfo {
    static var version: String { info("CFBundleShortVersionString") ?? "unknown" }
    static var commit: String? { info("MacAndreasCommit") }
    static var versionLine: String { commit.map { "\(version) (\($0))" } ?? version }

    private static func info(_ key: String) -> String? {
        guard let value = Bundle.main.object(forInfoDictionaryKey: key) as? String, !value.isEmpty else { return nil }
        return value
    }
}

enum Diagnostics {
    static let tailLines = 300
    static let maxLogBytes = 4 << 20

    static func sysctl(_ name: String) -> String? {
        var size = 0
        guard sysctlbyname(name, nil, &size, nil, 0) == 0, size > 0 else { return nil }
        var buffer = [CChar](repeating: 0, count: size)
        guard sysctlbyname(name, &buffer, &size, nil, 0) == 0 else { return nil }
        return String(cString: buffer)
    }

    static func summary(config: LauncherConfig, verify: VerifyResult?, conversion: ConversionState) -> String {
        var lines = [
            "MacAndreas \(AppInfo.versionLine)",
            "macOS \(ProcessInfo.processInfo.operatingSystemVersionString)",
            "Mac \(sysctl("hw.model") ?? "unknown"), \(sysctl("machdep.cpu.brand_string") ?? "unknown chip"), "
                + ByteCountFormatter.string(fromByteCount: Int64(ProcessInfo.processInfo.physicalMemory), countStyle: .memory),
        ]
        if let verify {
            lines.append("gta_sa.exe: \(verify.status), \(verify.build), \(verify.size) bytes, sha256 \(verify.sha256)")
        } else {
            lines.append("gta_sa.exe: not checked")
        }
        if !config.gamePath.isEmpty {
            let missing = missingGameData(config.gamePath)
            lines.append(missing.isEmpty ? "Game data: present" : "Game data missing: \(missing.joined(separator: ", "))")
        }
        switch conversion {
        case .upToDate: lines.append("Conversion: up to date")
        case .needed(let why): lines.append("Conversion: needed (\(why))")
        case .unavailable(let why): lines.append("Conversion: unavailable (\(why))")
        }
        if let stamp = try? String(contentsOf: Paths.stamp, encoding: .utf8) {
            lines.append("Stamp: " + stamp.replacingOccurrences(of: "\n", with: " "))
        }
        lines.append("Display: \(config.resolution), \(config.windowMode.rawValue), display \(config.display), skip intro \(config.skipIntro)")
        if let mods = try? String(contentsOf: Paths.modSettings, encoding: .utf8), !mods.isEmpty {
            lines.append("Mod settings:")
            lines.append(contentsOf: mods.split(whereSeparator: \.isNewline).map { "  " + $0 })
        }
        return lines.joined(separator: "\n")
    }

    static func scrub(_ text: String, gamePath: String) -> String {
        var out = text
        if !gamePath.isEmpty {
            out = out.replacingOccurrences(of: gamePath, with: "<game folder>")
        }
        out = out.replacingOccurrences(of: Paths.home.path, with: "~")
        let user = NSUserName()
        if !user.isEmpty {
            out = out.replacingOccurrences(of: "/Users/\(user)", with: "~")
        }
        return out
    }

    static func tail(_ url: URL, lines count: Int) -> String {
        guard let text = readEnd(url, bytes: 512 << 10) else { return "" }
        return text.split(separator: "\n", omittingEmptySubsequences: false).suffix(count).joined(separator: "\n")
    }

    static func readEnd(_ url: URL, bytes: Int) -> String? {
        guard let handle = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? handle.close() }
        let size = (try? handle.seekToEnd()) ?? 0
        let start = size > UInt64(bytes) ? size - UInt64(bytes) : 0
        try? handle.seek(toOffset: start)
        let data = (try? handle.readToEnd()) ?? Data()
        return String(decoding: data, as: UTF8.self)
    }

    static func clipboardText(summary: String, log: URL?, gamePath: String) -> String {
        var text = summary
        if let log {
            text += "\n\nLast \(tailLines) lines of \(log.lastPathComponent):\n" + tail(log, lines: tailLines)
        }
        return scrub(text, gamePath: gamePath)
    }

    static func exportReport(to destination: URL, logs: [URL], summary: String, gamePath: String) throws {
        let fm = FileManager.default
        let staging = fm.temporaryDirectory.appendingPathComponent("MacAndreas Bug Report \(UUID().uuidString)")
        let folder = staging.appendingPathComponent("MacAndreas Bug Report")
        try fm.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: staging) }
        try scrub(summary, gamePath: gamePath).write(to: folder.appendingPathComponent("diagnostics.txt"),
                                                      atomically: true, encoding: .utf8)
        for log in logs {
            let text = readEnd(log, bytes: maxLogBytes) ?? ""
            try scrub(text, gamePath: gamePath).write(to: folder.appendingPathComponent(log.lastPathComponent),
                                                      atomically: true, encoding: .utf8)
        }
        try? fm.removeItem(at: destination)
        let ditto = Process()
        ditto.executableURL = URL(fileURLWithPath: "/usr/bin/ditto")
        ditto.arguments = ["-c", "-k", "--keepParent", folder.path, destination.path]
        try ditto.run()
        ditto.waitUntilExit()
        guard ditto.terminationStatus == 0 else {
            throw ToolError.failed("Creating the bug report archive failed with status \(ditto.terminationStatus).")
        }
    }
}
