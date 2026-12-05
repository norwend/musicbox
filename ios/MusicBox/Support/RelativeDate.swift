import Foundation

/// Общий помощник относительной даты для «Недавнего» (UIX-3-2).
/// Сервер отдаёт `played_at` строкой `yyyy-MM-dd HH:mm:ss` в UTC.
enum RelativeDate {
    static func format(_ value: String) -> String {
        let formatter = DateFormatter()
        formatter.dateFormat = "yyyy-MM-dd HH:mm:ss"
        formatter.timeZone = TimeZone(identifier: "UTC")
        formatter.locale = Locale(identifier: "en_US_POSIX")
        guard let date = formatter.date(from: value) else { return value }
        return RelativeDateTimeFormatter().localizedString(for: date, relativeTo: Date())
    }
}
