import SwiftUI

struct UpdatesView: View {
    @ObservedObject var model: LauncherModel
    @ObservedObject var updates: UpdateStatus

    var body: some View {
        Form {
            Section("This version") {
                LabeledContent("MacAndreas", value: AppInfo.version)
                if let commit = AppInfo.commit {
                    LabeledContent("Commit", value: commit)
                }
            }
            Section("Updates") {
                if updates.available {
                    Toggle("Check for updates automatically", isOn: $updates.automaticChecks)
                    HStack {
                        Button("Check for Updates…") { updates.check?() }
                            .disabled(!updates.canCheck)
                        Spacer()
                        if let last = updates.lastChecked {
                            Text("Last checked \(last.formatted(date: .abbreviated, time: .shortened))")
                                .font(.caption).foregroundStyle(.secondary)
                        }
                    }
                    Text("Updates come from MacAndreas's GitHub releases and are verified before they are installed. After an update, the game is converted again only if the converter changed.")
                        .font(.caption).foregroundStyle(.secondary)
                } else {
                    Text("This build can't update itself. Official releases from GitHub update automatically.")
                        .foregroundStyle(.secondary)
                }
            }
        }
        .formStyle(.grouped)
        .navigationTitle("Updates")
    }
}
