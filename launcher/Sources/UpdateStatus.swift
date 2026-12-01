import Foundation

@MainActor
final class UpdateStatus: ObservableObject {
    @Published var available = false
    @Published var canCheck = false
    @Published var automaticChecks = true {
        didSet { if automaticChecks != oldValue { setAutomaticChecks?(automaticChecks) } }
    }
    @Published var lastChecked: Date?

    var check: (() -> Void)?
    var setAutomaticChecks: ((Bool) -> Void)?

    var feedURL: String? { Bundle.main.object(forInfoDictionaryKey: "SUFeedURL") as? String }

    func connect(canCheck: Bool, automaticChecks: Bool, lastChecked: Date?, check: @escaping () -> Void,
                 setAutomaticChecks: @escaping (Bool) -> Void) {
        self.check = check
        self.setAutomaticChecks = nil
        self.automaticChecks = automaticChecks
        self.setAutomaticChecks = setAutomaticChecks
        self.canCheck = canCheck
        self.lastChecked = lastChecked
        available = true
    }
}
