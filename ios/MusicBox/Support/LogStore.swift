import Foundation
import Observation

/// Кольцевой буфер логов приложения (LOG-3). Живёт в AppModel; только MainActor.
@Observable
@MainActor
final class LogStore {
    static let maxEntries = 1000

    private(set) var entries: [String] = []

    /// Тот же формат времени, что и у сервера (LOG-1) — для сопоставления логов.
    private static let formatter: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "yyyy-MM-dd'T'HH:mm:ss.SSSZZZZZ"   // offset "+03:00", как у сервера
        return f
    }()

    func append(_ category: String, _ message: String) {
        let stamp = Self.formatter.string(from: Date())
        entries.append("\(stamp) [\(category)] \(message)")
        if entries.count > Self.maxEntries {
            entries.removeFirst(entries.count - Self.maxEntries)
        }
    }

    var text: String { entries.joined(separator: "\n") }

    func clear() { entries.removeAll() }
}
