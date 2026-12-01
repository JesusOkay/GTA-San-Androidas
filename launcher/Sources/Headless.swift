import AppKit
import SwiftUI

@MainActor
enum Headless {
    static func run(_ args: [String]) -> Int32 {
        var config = LauncherConfig.load()
        let displays = availableDisplays()
        if config.display >= displays.count { config.display = 0 }
        if config.width == 0 || config.height == 0 {
            let r = defaultResolution(for: displays.first { $0.id == config.display })
            config.width = r.width
            config.height = r.height
        }
        var command = "status"
        var operand = ""
        var screen = Screen.play
        var i = 0
        while i < args.count {
            let a = args[i]
            if a == "--game", i + 1 < args.count {
                config.gamePath = args[i + 1]
                i += 2
                continue
            }
            if a == "--screen", i + 1 < args.count, let s = Screen(rawValue: args[i + 1]) {
                screen = s
                i += 2
                continue
            }
            if command == "snapshot" || command == "report", operand.isEmpty, i > 0 {
                operand = a
            } else {
                command = a
            }
            i += 1
        }
        if command == "snapshot" {
            return snapshot(config, screen: screen, to: operand)
        }
        if command == "report" {
            return report(config, to: operand)
        }
        if command == "check-updates" {
            return checkUpdates()
        }
        if config.gamePath.isEmpty {
            print("no game folder; pass --game DIR")
            return 64
        }
        let verify: VerifyResult
        do {
            verify = try verifyGame(config.gamePath)
        } catch {
            print("verify: \(error)")
            return 1
        }
        print("game: \(verify.path) \(verify.build) \(verify.status)")
        guard verify.supported else {
            print(verify.message)
            return 2
        }
        let state = conversionState(exeSha256: verify.sha256)
        switch command {
        case "status", "verify":
            print("conversion: \(describe(state))")
            print("sa-host \(hostArguments(config).joined(separator: " "))")
            return 0
        case "convert":
            if state == .upToDate {
                print("conversion: up to date")
                return 0
            }
            if case .unavailable(let why) = state {
                print("conversion: \(why)")
                return 1
            }
            var lastPhase = ""
            var lastTenth = -1
            do {
                try convertGame(exe: verify.path) { p in
                    if p.phase != lastPhase {
                        lastPhase = p.phase
                        print("phase: \(p.phase)")
                    }
                    if let f = p.fraction, Int(f * 10) != lastTenth {
                        lastTenth = Int(f * 10)
                        print(String(format: "progress: %.0f%% (%@)", f * 100, p.line))
                    }
                }
                try Stamp.current(exeSha256: verify.sha256).save()
            } catch {
                print("convert: \(error)")
                return 1
            }
            print("conversion: \(describe(conversionState(exeSha256: verify.sha256)))")
            return 0
        default:
            print("usage: MacAndreas --headless [--game DIR] status|convert|snapshot FILE.png|report FILE.zip|check-updates")
            return 64
        }
    }

    static func snapshot(_ config: LauncherConfig, screen: Screen, to path: String) -> Int32 {
        guard !path.isEmpty else {
            print("usage: MacAndreas --headless [--game DIR] [--screen play|settings|storage|logs|updates] snapshot FILE.png")
            return 64
        }
        let model = LauncherModel(config: config)
        model.screen = screen
        if !config.gamePath.isEmpty, let v = try? verifyGame(config.gamePath) {
            model.verify = v
            model.gameDataMissing = missingGameData(config.gamePath)
            model.conversion = v.supported ? conversionState(exeSha256: v.sha256) : .unavailable(v.message)
        }
        _ = NSApplication.shared
        let host = NSHostingView(rootView: ContentView(model: model))
        let size = NSSize(width: 900, height: 680)
        let window = NSWindow(contentRect: NSRect(origin: .zero, size: size), styleMask: [.titled],
                              backing: .buffered, defer: false)
        window.appearance = NSAppearance(named: .aqua)
        host.frame = NSRect(origin: .zero, size: size)
        window.contentView = host
        host.layoutSubtreeIfNeeded()
        RunLoop.main.run(until: Date().addingTimeInterval(screen == .storage ? 3 : 0.5))
        guard let rep = host.bitmapImageRepForCachingDisplay(in: host.bounds) else {
            print("snapshot: rendering failed")
            return 1
        }
        host.cacheDisplay(in: host.bounds, to: rep)
        guard let png = rep.representation(using: .png, properties: [:]) else {
            print("snapshot: encoding failed")
            return 1
        }
        do {
            try png.write(to: URL(fileURLWithPath: path))
        } catch {
            print("snapshot: \(error)")
            return 1
        }
        print("snapshot: \(path)")
        return 0
    }

    static func report(_ config: LauncherConfig, to path: String) -> Int32 {
        guard !path.isEmpty else {
            print("usage: MacAndreas --headless [--game DIR] report FILE.zip")
            return 64
        }
        let verify = config.gamePath.isEmpty ? nil : try? verifyGame(config.gamePath)
        let state = verify.map { $0.supported ? conversionState(exeSha256: $0.sha256) : .unavailable($0.message) }
            ?? .unavailable("no game folder")
        let summary = Diagnostics.summary(config: config, verify: verify, conversion: state)
        do {
            try Diagnostics.exportReport(to: URL(fileURLWithPath: path), logs: Array(Paths.logFiles().prefix(6)),
                                         summary: summary, gamePath: config.gamePath)
        } catch {
            print("report: \(error)")
            return 1
        }
        print("report: \(path)")
        return 0
    }

    static func checkUpdates() -> Int32 {
        let checker = UpdateChecker()
        var done = false
        Task {
            await checker.check(userInitiated: true)
            done = true
        }
        while !done {
            RunLoop.main.run(until: Date().addingTimeInterval(0.1))
        }
        print("current: \(UpdateChecker.currentVersion?.description ?? "unknown")")
        if let problem = checker.problem {
            print("check: \(problem)")
            return 1
        }
        if let latest = checker.latest {
            print("latest: \(latest.tag_name) \(latest.download?.absoluteString ?? "")")
            print(checker.newer ? "update: available" : "update: none")
        } else {
            print("latest: none")
        }
        return 0
    }

    static func describe(_ state: ConversionState) -> String {
        switch state {
        case .upToDate: return "up to date"
        case .needed(let why): return "needed: \(why)"
        case .unavailable(let why): return "unavailable: \(why)"
        }
    }
}
