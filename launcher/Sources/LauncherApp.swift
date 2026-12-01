import AppKit
import SwiftUI

@main
@MainActor
enum Main {
    static func main() {
        let args = Array(CommandLine.arguments.dropFirst())
        if args.first == "--headless" {
            exit(Headless.run(Array(args.dropFirst())))
        }
        LauncherApp.main()
    }
}

final class LauncherDelegate: NSObject, NSApplicationDelegate {
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
}

struct LauncherApp: App {
    @NSApplicationDelegateAdaptor(LauncherDelegate.self) var delegate
    @StateObject private var model = LauncherModel()
    @StateObject private var updater = Updater()

    var body: some Scene {
        Window("MacAndreas", id: "main") {
            ContentView(model: model)
                .onAppear { updater.connect(model.updates) }
        }
        .windowResizability(.contentMinSize)
        .commands {
            CommandGroup(after: .appInfo) {
                Button("Check for Updates…") { updater.checkForUpdates() }
                    .disabled(!updater.available || !updater.canCheckForUpdates)
            }
            CommandGroup(replacing: .help) {
                Button("Show Logs") { model.screen = .logs }
                Button("MacAndreas on GitHub") {
                    NSWorkspace.shared.open(URL(string: "https://github.com/chocoguy/MacAndreas")!)
                }
            }
        }
    }
}
