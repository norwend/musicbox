import SwiftUI

/// Вкладка «Лента» (UIX-3): «Недавнее» (топ-3) + карточки рекомендаций.
/// Обновление: pull-to-refresh, возврат из фона (`scenePhase == .active`), автоцикл
/// каждые 120 с (при ошибке — 30 с, UIX-13-3), первая загрузка немедленно.
struct FeedView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.scenePhase) private var scenePhase
    @State private var trackNotFound = false
    @State private var showAllRecent = false

    private var isEmpty: Bool {
        model.recentPlays.isEmpty && model.recommendations.isEmpty
    }

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: 24) {
                    if !model.recentPlays.isEmpty {
                        recentSection
                    }
                    if !model.recommendations.isEmpty {
                        recommendationsSection
                    }
                }
                .padding(.bottom, 24)
            }
            .navigationTitle(L10n.feed)
            .navigationDestination(isPresented: $showAllRecent) {
                AllRecentView()
            }
            .statusOverlay(
                StatusOverlay(
                    state: feedState,
                    isEmpty: isEmpty,
                    emptyTitle: L10n.feedEmpty,
                    emptySystemImage: "sparkles.rectangle.stack",
                    emptyDescription: Text(L10n.feedEmptyDescription),
                    retry: { Task { await reload() } },
                    bannerOnNonEmpty: true))
            .safeAreaInset(edge: .top, spacing: 0) {
                if trackNotFound {
                    ErrorBanner(
                        message: L10n.trackNotFound,
                        onClose: { trackNotFound = false })
                }
            }
            .refreshable { await reload() }
            .task {
                // Первая загрузка — немедленно; далее 120 с, при ошибке — 30 с (UIX-13-3).
                while !Task.isCancelled {
                    await reload()
                    let failed = feedState.errorMessage != nil
                    try? await Task.sleep(for: .seconds(failed ? 30 : 120))
                }
            }
            .onChange(of: scenePhase) { _, newPhase in
                guard newPhase == .active else { return }
                Task { await reload() }
            }
        }
    }

    private func reload() async {
        await model.loadRecentPlays()
        await model.loadRecommendations()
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

    // MARK: «Недавнее» (UIX-3-2)

    private var recentSection: some View {
        VStack(alignment: .leading, spacing: 12) {
            Button {
                showAllRecent = true
            } label: {
                HStack(spacing: 4) {
                    Text(L10n.recentlyPlayed)
                        .font(.title2.weight(.semibold))
                    Image(systemName: "chevron.right")
                        .font(.subheadline)
                        .foregroundStyle(.secondary)
                }
                .frame(minHeight: 44)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(L10n.recentlyPlayed)

            VStack(spacing: 0) {
                ForEach(Array(model.recentPlays.prefix(3))) { play in
                    RecentPlayRow(
                        play: play,
                        queue: model.recentPlays.map(\.track))
                }
            }
        }
        .padding(.horizontal, 16)
    }

    // MARK: «Рекомендации» (UIX-3-4)

    private var recommendationsSection: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(L10n.recommendations)
                .font(.title2.weight(.semibold))

            ScrollView(.horizontal, showsIndicators: false) {
                LazyHStack(spacing: 12) {
                    ForEach(model.recommendations) { card in
                        RecommendationCardView(
                            card: card,
                            onPlay: { play(card) })
                    }
                }
            }
        }
        .padding(.horizontal, 16)
    }

    /// Запуск из рекомендации: локальное совпадение → play; иначе поиск и первый
    /// результат; ничего не найдено — баннер `trackNotFound`. Search — только по тапу.
    private func play(_ card: RecommendationCard) {
        Task {
            if let track = matchedTrack(for: card) {
                await model.play(track: track)
            } else {
                await model.search("\(card.track) \(card.artist)")
                if let first = model.searchResults.first {
                    await model.play(track: first)
                } else {
                    trackNotFound = true
                }
            }
        }
    }

    private func matchedTrack(for card: RecommendationCard) -> Track? {
        model.tracks.first { $0.title == card.track && $0.artist == card.artist }
    }
}

/// Строка «Недавнего» (UIX-3-2): обложка 44×44, название/исполнитель, дата.
struct RecentPlayRow: View {
    @Environment(AppModel.self) private var model
    let play: RecentPlay
    let queue: [Track]

    var body: some View {
        Button {
            Task { await model.play(track: play.track, queue: queue) }
        } label: {
            HStack(spacing: 12) {
                ArtworkView(
                    artworkID: model.artworkID(forTrack: play.track),
                    placeholderIcon: "music.note")
                    .frame(width: 44, height: 44)
                    .clipShape(RoundedRectangle(cornerRadius: 6))
                VStack(alignment: .leading, spacing: 2) {
                    Text(play.track.title)
                        .font(.body)
                        .lineLimit(1)
                    Text(play.track.artist)
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .lineLimit(1)
                }
                Spacer()
                Text(RelativeDate.format(play.playedAt))
                    .font(.caption2)
                    .foregroundStyle(.secondary)
            }
            .frame(minHeight: 44)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }
}

/// Карточка рекомендации (UIX-3-4): обложка 120×120, Play 40 по центру, подписи.
private struct RecommendationCardView: View {
    @Environment(AppModel.self) private var model
    let card: RecommendationCard
    let onPlay: () -> Void

    private var matchedTrack: Track? {
        model.tracks.first { $0.title == card.track && $0.artist == card.artist }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            ZStack {
                cover
                Button(action: onPlay) {
                    Image(systemName: "play.circle.fill")
                        .font(.system(size: 40))
                        .foregroundStyle(.white)
                        .shadow(radius: 4)
                        .frame(minWidth: 44, minHeight: 44)
                }
                .buttonStyle(.plain)
                .accessibilityLabel(L10n.play)
            }
            .frame(width: 120, height: 120)
            .clipShape(RoundedRectangle(cornerRadius: 12))

            VStack(alignment: .leading, spacing: 2) {
                Text(card.track)
                    .font(.subheadline.weight(.semibold))
                    .lineLimit(1)
                Text("\(card.artist) · \(card.reason)")
                    .font(.caption2)
                    .foregroundStyle(.secondary)
                    .lineLimit(2)
            }
            .frame(width: 120, alignment: .leading)
        }
    }

    @ViewBuilder
    private var cover: some View {
        if let track = matchedTrack {
            ArtworkView(artworkID: model.artworkID(forTrack: track))
        } else {
            Rectangle()
                .fill(.quaternary)
                .overlay {
                    Image(systemName: "music.note")
                        .foregroundStyle(.secondary)
                }
        }
    }
}
