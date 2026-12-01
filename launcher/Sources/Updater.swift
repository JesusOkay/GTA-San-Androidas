import Combine
import Foundation
import Sparkle

@MainActor
final class Updater: ObservableObject {
    private let controller: SPUStandardUpdaterController?
    private var observations: [AnyCancellable] = []

    @Published private(set) var canCheckForUpdates = false

    var available: Bool { controller != nil }

    init() {
        let key = Bundle.main.object(forInfoDictionaryKey: "SUPublicEDKey") as? String ?? ""
        controller = key.isEmpty ? nil
            : SPUStandardUpdaterController(startingUpdater: true, updaterDelegate: nil, userDriverDelegate: nil)
        if let updater = controller?.updater {
            updater.publisher(for: \.canCheckForUpdates)
                .receive(on: RunLoop.main)
                .sink { [weak self] value in self?.canCheckForUpdates = value }
                .store(in: &observations)
        }
    }

    var automaticallyChecksForUpdates: Bool {
        get { controller?.updater.automaticallyChecksForUpdates ?? false }
        set { controller?.updater.automaticallyChecksForUpdates = newValue }
    }

    func checkForUpdates() {
        controller?.checkForUpdates(nil)
    }

    func connect(_ status: UpdateStatus) {
        guard let updater = controller?.updater else { return }
        status.connect(canCheck: updater.canCheckForUpdates, automaticChecks: updater.automaticallyChecksForUpdates,
                       lastChecked: updater.lastUpdateCheckDate,
                       check: { [weak self] in self?.checkForUpdates() },
                       setAutomaticChecks: { [weak self] in self?.automaticallyChecksForUpdates = $0 })
        updater.publisher(for: \.canCheckForUpdates)
            .receive(on: RunLoop.main)
            .sink { [weak status] value in status?.canCheck = value }
            .store(in: &observations)
        updater.publisher(for: \.lastUpdateCheckDate)
            .receive(on: RunLoop.main)
            .sink { [weak status] value in status?.lastChecked = value }
            .store(in: &observations)
    }
}
