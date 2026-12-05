import SwiftUI

/// Вкладка «Лента»: недавно прослушанные + рекомендации аддонов.
/// Пустое состояние показывается только при реальной пустоте (docs/audit/ui.md FE1).
struct FeedView: View {
    @Environment(AppModel.self) private var model

    private static let dbDateFormatter: DateFormatter = {
        let formatter = DateFormatter()
        formatter.dateFormat = "yyyy-MM-dd HH:mm:ss"
        formatter.timeZone = TimeZone(identifier: "UTC")
        formatter.locale = Locale(identifier: "en_US_POSIX")
        return formatter
    }()

    private var isEmpty: Bool {
        model.recentPlays.isEmpty && model.recommendations.isEmpty
    }

    var body: some View {
        NavigationStack {
            List {
                if !model.recentPlays.isEmpty {
                    Section(L10n.recentlyPlayed) {
                        ForEach(model.recentPlays) { play in
                            Button {
                                Task { await model.play(track: play.track, queue: model.recentPlays.map(\.track)) }
                            } label: {
                                HStack {
                                    VStack(alignment: .leading, spacing: 2) {
                                        Text(play.track.title)
                                        Text(play.track.artist)
                                            .font(.caption)
                                            .foregroundStyle(.secondary)
                                    }
                                    Spacer()
                                    Text(relativeDate(play.playedAt))
                                        .font(.caption2)
                                        .foregroundStyle(.secondary)
                                }
                            }
                            .buttonStyle(.plain)
                        }
                    }
                }

                if !model.recommendations.isEmpty {
                    Section(L10n.recommendations) {
                        ForEach(model.recommendations) { card in
                            HStack(spacing: 12) {
                                Image(systemName: "sparkles")
                                    .foregroundStyle(.secondary)
                                VStack(alignment: .leading, spacing: 2) {
                                    Text(card.track)
                                    Text("\(card.artist) · \(card.reason)")
                                        .font(.caption)
                                        .foregroundStyle(.secondary)
                                }
                            }
                        }
                    }
                }
            }
            .navigationTitle(L10n.feed)
            .statusOverlay(
                StatusOverlay(
                    state: feedState,
                    isEmpty: isEmpty,
                    emptyTitle: L10n.feedEmpty,
                    emptySystemImage: "sparkles.rectangle.stack",
                    emptyDescription: Text(L10n.feedEmptyDescription),
                    retry: {
                        Task {
                            await model.loadRecentPlays()
                            await model.loadRecommendations()
                        }
                    },
                    bannerOnNonEmpty: true))
            .task {
                await model.loadRecentPlays()
                await model.loadRecommendations()
            }
            .refreshable {
                await model.loadRecentPlays()
                await model.loadRecommendations()
            }
        }
    }

    /// Сводное состояние ленты: ошибка/загрузка из двух ресурсов.
    private var feedState: LoadState {
        if model.recentPlaysState == .loading || model.recommendationsState == .loading {
            return .loading
        }
        if let message = model.recentPlaysState.errorMessage {
            return .failed(message)
        }
        if let message = model.recommendationsState.errorMessage {
            return .failed(message)
        }
        return .loaded
    }

    private func relativeDate(_ value: String) -> String {
        if let date = Self.dbDateFormatter.date(from: value) {
            return RelativeDateTimeFormatter().localizedString(for: date, relativeTo: Date())
        }
        return value
    }
}
