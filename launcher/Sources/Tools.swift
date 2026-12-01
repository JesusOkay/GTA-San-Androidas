import Darwin
import Foundation

struct VerifyResult: Decodable, Equatable {
    var path: String
    var status: String
    var build: String
    var size: Int
    var sha256: String
    var message: String

    var supported: Bool { status == "supported" }
}

enum ToolError: Error, CustomStringConvertible {
    case missing(String)
    case failed(String)
    case cancelled

    var description: String {
        switch self {
        case .missing(let what): return "\(what) is missing from the app bundle"
        case .failed(let text): return text
        case .cancelled: return "Conversion cancelled."
        }
    }
}

struct ProcessOutput {
    var status: Int32
    var stdout: String
    var stderr: String
}

func runTool(_ url: URL, _ arguments: [String]) throws -> ProcessOutput {
    guard Paths.exists(url) else { throw ToolError.missing(url.lastPathComponent) }
    let process = Process()
    process.executableURL = url
    process.arguments = arguments
    let out = Pipe()
    let err = Pipe()
    process.standardOutput = out
    process.standardError = err
    try process.run()
    let outData = out.fileHandleForReading.readDataToEndOfFile()
    let errData = err.fileHandleForReading.readDataToEndOfFile()
    process.waitUntilExit()
    return ProcessOutput(status: process.terminationStatus,
                         stdout: String(decoding: outData, as: UTF8.self),
                         stderr: String(decoding: errData, as: UTF8.self))
}

func verifyGame(_ gamePath: String) throws -> VerifyResult {
    let output = try runTool(Paths.tool("sa-verify"), ["--json", gamePath])
    if let data = output.stdout.data(using: .utf8), !output.stdout.isEmpty,
       let result = try? JSONDecoder().decode(VerifyResult.self, from: data) {
        return result
    }
    let text = output.stderr.trimmingCharacters(in: .whitespacesAndNewlines)
    throw ToolError.failed(text.isEmpty ? "sa-verify failed with status \(output.status)" : text)
}

struct ConvertProgress {
    var phase: String
    var fraction: Double?
    var line: String
}

final class ConversionHandle: @unchecked Sendable {
    private let lock = NSLock()
    private var process: Process?
    private var cancelled = false

    var isCancelled: Bool {
        lock.lock()
        defer { lock.unlock() }
        return cancelled
    }

    func attach(_ p: Process) {
        lock.lock()
        process = p
        let stop = cancelled
        lock.unlock()
        if stop { terminateTree(p.processIdentifier) }
    }

    func cancel() {
        lock.lock()
        cancelled = true
        let p = process
        lock.unlock()
        if let p, p.isRunning { terminateTree(p.processIdentifier) }
    }
}

func childProcesses(_ pid: Int32) -> [Int32] {
    let process = Process()
    process.executableURL = URL(fileURLWithPath: "/usr/bin/pgrep")
    process.arguments = ["-P", String(pid)]
    let out = Pipe()
    process.standardOutput = out
    process.standardError = FileHandle.nullDevice
    guard (try? process.run()) != nil else { return [] }
    let data = out.fileHandleForReading.readDataToEndOfFile()
    process.waitUntilExit()
    return String(decoding: data, as: UTF8.self).split(whereSeparator: \.isNewline).compactMap { Int32($0) }
}

func terminateTree(_ pid: Int32) {
    for child in childProcesses(pid) {
        terminateTree(child)
    }
    kill(pid, SIGTERM)
}

let conversionSpaceNeeded: Int64 = 1_500_000_000

func freeSpace(near url: URL) -> Int64? {
    var probe = url
    while !Paths.exists(probe), probe.pathComponents.count > 1 {
        probe.deleteLastPathComponent()
    }
    let values = try? probe.resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey])
    return values?.volumeAvailableCapacityForImportantUsage
}

func conversionInputsMissing() -> String? {
    if !Paths.exists(Paths.tool("sa-recomp")) { return "sa-recomp is missing from the app bundle" }
    if !Paths.exists(Paths.intrinsics) { return "guest_intrinsics.bc is missing from the app bundle" }
    if !Paths.exists(Paths.analysis.appendingPathComponent("functions.json")) {
        return "The analysis data is missing from the app bundle. Reinstall MacAndreas."
    }
    return nil
}

func resolveCaseInsensitive(_ base: URL, _ relative: String) -> URL? {
    var current = base
    for part in relative.split(separator: "/") {
        let names = (try? FileManager.default.contentsOfDirectory(atPath: current.path)) ?? []
        guard let match = names.first(where: { $0.lowercased() == part.lowercased() }) else { return nil }
        current.appendPathComponent(match)
    }
    return current
}

func missingGameData(_ gamePath: String) -> [String] {
    let base = URL(fileURLWithPath: gamePath)
    return ["models/gta3.img", "data/gta.dat", "audio"].filter { resolveCaseInsensitive(base, $0) == nil }
}

struct ConvertEvent: Decodable {
    var event: String
    var stage: String?
    var done: Double?
    var total: Double?
    var message: String?
    var fix: String?
}

func progress(for event: ConvertEvent) -> ConvertProgress? {
    let share = event.total.map { $0 > 0 ? (event.done ?? 0) / $0 : 0 } ?? 0
    switch (event.event, event.stage) {
    case ("stage", "lift"):
        return ConvertProgress(phase: "Lifting", fraction: 0, line: "Lifting the game's functions")
    case ("progress", "lift"):
        return ConvertProgress(phase: "Lifting", fraction: 0.5 * share,
                               line: share >= 0.99 ? "Lifting the last, largest functions; this can take a few minutes"
                                                   : "Lifted \(Int(event.done ?? 0)) of \(Int(event.total ?? 0)) functions")
    case ("stage", "compile"):
        return ConvertProgress(phase: "Compiling", fraction: 0.5, line: "Compiling for Apple silicon")
    case ("progress", "compile"):
        return ConvertProgress(phase: "Compiling", fraction: 0.5 + 0.47 * share,
                               line: "Compiled \(Int(event.done ?? 0)) of \(Int(event.total ?? 0)) modules")
    case ("stage", "link"):
        return ConvertProgress(phase: "Linking", fraction: 0.97, line: "Linking the game library")
    case ("result", _):
        return ConvertProgress(phase: "Done", fraction: 1, line: "Conversion finished")
    default:
        return nil
    }
}

func convertGame(exe: String, handle: ConversionHandle? = nil, onProgress: @escaping (ConvertProgress) -> Void) throws {
    if let missing = conversionInputsMissing() { throw ToolError.failed(missing) }
    if let free = freeSpace(near: Paths.support), free < conversionSpaceNeeded {
        let formatter = ByteCountFormatter()
        throw ToolError.failed("Converting needs about \(formatter.string(fromByteCount: conversionSpaceNeeded)) free; "
                               + "only \(formatter.string(fromByteCount: free)) is available. Free up space and try again.")
    }
    let fm = FileManager.default
    try fm.createDirectory(at: Paths.build, withIntermediateDirectories: true)
    try? fm.removeItem(at: Paths.stamp)
    let logURL = try Paths.newLog("sa-recomp")
    let log = try FileHandle(forWritingTo: logURL)
    defer { try? log.close() }
    let process = Process()
    process.executableURL = Paths.tool("sa-recomp")
    process.arguments = ["build", "--exe", exe, "--analysis", Paths.analysis.path, "--manifest", Paths.manifest.path,
                         "--runtime", Paths.intrinsics.path, "--out", Paths.build.path, "--json"]
    let out = Pipe()
    process.standardOutput = out
    process.standardError = log
    try process.run()
    handle?.attach(process)
    var failure: ConvertEvent?
    var pending = Data()
    let reader = out.fileHandleForReading
    while true {
        let chunk = reader.availableData
        if chunk.isEmpty { break }
        pending.append(chunk)
        while let index = pending.firstIndex(of: 0x0a) {
            let line = pending[pending.startIndex..<index]
            pending.removeSubrange(pending.startIndex...index)
            guard let event = try? JSONDecoder().decode(ConvertEvent.self, from: Data(line)) else { continue }
            if event.event == "error" { failure = event }
            if let p = progress(for: event) { onProgress(p) }
        }
    }
    process.waitUntilExit()
    if handle?.isCancelled == true {
        try? fm.removeItem(at: Paths.shards)
        throw ToolError.cancelled
    }
    guard process.terminationStatus == 0, Paths.exists(Paths.nativeLibrary) else {
        var text = failure?.message ?? "Conversion failed with status \(process.terminationStatus)."
        if let fix = failure?.fix, !fix.isEmpty { text += " " + fix }
        throw ToolError.failed(text + " The log is \(logURL.lastPathComponent) in the Logs tab.")
    }
    try? fm.removeItem(at: Paths.shards)
    for leftover in ["functable.o", "libSystem.tbd", "tso.txt", "unresolved_jumps.txt"] {
        try? fm.removeItem(at: Paths.build.appendingPathComponent(leftover))
    }
}

func hostArguments(_ config: LauncherConfig) -> [String] {
    var args = ["--game", config.gamePath, "--native", Paths.nativeLibrary.path, "--manifest", Paths.manifest.path,
                "--window-mode", config.windowMode.rawValue, "--display", String(config.display)]
    if config.width >= 640 && config.height >= 480 {
        args += ["--resolution", config.resolution]
    }
    if config.skipIntro { args.append("--skip-intro") }
    if Paths.exists(Paths.modSettingsSchema) {
        args += ["--settings-schema", Paths.modSettingsSchema.path, "--settings", Paths.modSettings.path]
    }
    return args
}

func launchHost(_ config: LauncherConfig, onExit: @escaping (Int32) -> Void) throws -> (Process, URL) {
    let logURL = try Paths.newLog("sa-host")
    let log = try FileHandle(forWritingTo: logURL)
    let process = Process()
    process.executableURL = Paths.tool("sa-host")
    process.arguments = hostArguments(config)
    process.currentDirectoryURL = URL(fileURLWithPath: config.gamePath)
    process.standardOutput = log
    process.standardError = log
    process.terminationHandler = { p in
        try? log.close()
        onExit(p.terminationStatus)
    }
    try process.run()
    return (process, logURL)
}
