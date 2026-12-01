import AppKit
import SwiftUI
import UserNotifications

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

final class LauncherDelegate: NSObject, NSApplicationDelegate, UNUserNotificationCenterDelegate {
    func applicationDidFinishLaunching(_ notification: Notification) {
        UNUserNotificationCenter.current().delegate = self
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    nonisolated func userNotificationCenter(_ center: UNUserNotificationCenter, willPresent notification: UNNotification,
                                            withCompletionHandler completionHandler: @escaping (UNNotificationPresentationOptions) -> Void) {
        completionHandler([.banner, .sound])
    }

    nonisolated func userNotificationCenter(_ center: UNUserNotificationCenter, didReceive response: UNNotificationResponse,
                                            withCompletionHandler completionHandler: @escaping () -> Void) {
        DispatchQueue.main.async {
            NSApp.activate()
            NotificationCenter.default.post(name: .showUpdates, object: nil)
        }
        completionHandler()
    }
}

struct LauncherApp: App {
    @NSApplicationDelegateAdaptor(LauncherDelegate.self) var delegate
    @StateObject private var model = LauncherModel()

    var body: some Scene {
        Window("MacAndreas", id: "main") {
            ContentView(model: model)
        }
        .windowResizability(.contentMinSize)
        .commands {
            CommandGroup(after: .appInfo) {
                Button("Check for Updates…") {
                    model.screen = .updates
                    Task { await model.updates.check(userInitiated: true) }
                }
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
