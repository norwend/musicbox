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

/// Единый форматер длительности (строго mm:ss, часы не показываются) —
/// docs/audit/ui.md G7, BUG-14.
enum DurationFormat {
    static func string(_ seconds: Int) -> String {
        let s = max(0, seconds)
        return String(format: "%d:%02d", s / 60, s % 60)
    }
}
