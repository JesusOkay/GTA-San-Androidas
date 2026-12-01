import SwiftUI

struct UpdatesView: View {
    @ObservedObject var updates: UpdateChecker

    var body: some View {
        Form {
            Section("This version") {
                LabeledContent("MacAndreas", value: UpdateChecker.currentVersion?.description ?? AppInfo.version)
                if let commit = AppInfo.commit {
                    LabeledContent("Commit", value: commit)
                }
            }
            Section("Latest release on GitHub") {
                if let latest = updates.latest {
                    LabeledContent("Version", value: latest.version?.description ?? latest.tag_name)
                    if let date = latest.publishedDate {
                        LabeledContent("Published", value: date.formatted(date: .abbreviated, time: .omitted))
                    }
                    if updates.newer {
                        Label("A newer version is available.", systemImage: "arrow.down.circle.fill").foregroundStyle(.blue)
                        HStack {
                            Button("Download") { updates.download() }
                                .keyboardShortcut(.defaultAction)
                            Button("Release Page") { NSWorkspace.shared.open(URL(string: latest.html_url)!) }
                        }
                        Text("Unzip the download and replace MacAndreas in Applications. Your converted game, saves and settings stay where they are; the game is converted again only if the converter changed.")
                            .font(.caption).foregroundStyle(.secondary)
                    } else {
                        Label("You have the latest version.", systemImage: "checkmark.circle.fill").foregroundStyle(.green)
                    }
                    if let body = latest.body, !body.isEmpty, updates.newer {
                        Text((try? AttributedString(markdown: body, options: .init(interpretedSyntax: .inlineOnlyPreservingWhitespace))) ?? AttributedString(body))
                            .font(.callout)
                            .textSelection(.enabled)
                    }
                } else if !updates.checking {
                    Text(updates.lastChecked == nil ? "Not checked yet." : "No releases on GitHub yet.")
                        .foregroundStyle(.secondary)
                }
                if let problem = updates.problem {
                    Label(problem, systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange)
                }
                HStack {
                    Button("Check Now") { Task { await updates.check(userInitiated: true) } }
                        .disabled(updates.checking)
                    if updates.checking { ProgressView().controlSize(.small) }
                    Spacer()
                    if let last = updates.lastChecked {
                        Text("Last checked \(last.formatted(date: .abbreviated, time: .shortened))")
                            .font(.caption).foregroundStyle(.secondary)
                    }
                }
                Toggle("Check for new versions once a day", isOn: $updates.automaticChecks)
            }
        }
        .formStyle(.grouped)
        .navigationTitle("Updates")
    }
}
