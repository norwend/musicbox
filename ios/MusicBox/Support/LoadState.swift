import Foundation

/// Состояние загрузки одного ресурса (коллекции/экрана).
/// Заменяет глобальные `isLoading`/`errorMessage`, чтобы ошибка одного ресурса
/// не «протекала» в другой (docs/audit/ui.md G2).
enum LoadState: Equatable {
    case idle
    case loading
    case loaded
    case failed(String)

    var isLoading: Bool { self == .loading }

    var errorMessage: String? {
        if case .failed(let message) = self { return message }
        return nil
    }
}

/// Единый форматер длительности (часы:минуты:секунды) — docs/audit/ui.md G7.
enum DurationFormat {
    private static let formatter: DateComponentsFormatter = {
        let formatter = DateComponentsFormatter()
        formatter.unitsStyle = .positional
        formatter.allowedUnits = [.hour, .minute, .second]
        formatter.zeroFormattingBehavior = .pad
        return formatter
    }()

    static func string(_ seconds: Int) -> String {
        formatter.string(from: TimeInterval(max(0, seconds))) ?? "0:00"
    }
}
