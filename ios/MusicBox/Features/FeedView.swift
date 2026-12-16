import SwiftUI

/// Вкладка «Лента» (UIX-3 + PLUG-9): один вызов /api/v1/feed, рендер секций
/// по kind (recent — топ-3; cards — карточки album/track и текстовые полосы).
/// Порядок секций — как пришёл от сервера.
struct FeedView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.scenePhase) private var scenePhase
    @State private var trackNotFound = false
    @State private var showAllRecent = false
    @State private var pushedAlbum: Album?
    @State private var pushedArtist: Artist?

    private var isEmpty: Bool {
        model.feedSections.allSatisfy(\.isEmpty)
    }

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: 24) {
                    ForEach(model.feedSections) { section in
                        sectionView(section)
                    }
                }
                .padding(.bottom, 24)
            }
            // BUG-16 (light mode): фон экрана как у List(.insetGrouped), чтобы
            // карточка GroupedTrackList была видна.
            .background(Color(.systemGroupedBackground))
            .navigationTitle(L10n.feed)
            .navigationDestination(isPresented: $showAllRecent) {
                AllRecentView()
            }
            .navigationDestination(item: $pushedAlbum) { AlbumView(album: $0) }
            .navigationDestination(item: $pushedArtist) { ArtistView(artist: $0) }
            .statusOverlay(
                StatusOverlay(
                    state: model.feedState,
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
                // Первая загрузка — немедленно; далее 120 с, при ошибке — 30 с.
                while !Task.isCancelled {
                    await reload()
                    let failed = model.feedState.errorMessage != nil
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
        // BUG-9: обложки recent-строк берутся из model.albums.
        if model.albumsState != .loaded {
            await model.loadAlbums()
        }
        await model.loadFeed()
    }

    @ViewBuilder
    private func sectionView(_ section: FeedSection) -> some View {
        switch section.kind {
        case "recent":
            recentSection(section)
        case "cards":
            cardsSection(section)
        default:
            EmptyView()
        }
    }

    // MARK: recent (UIX-3-2, топ-3 из секции)

    private func recentSection(_ section: FeedSection) -> some View {
        VStack(alignment: .leading, spacing: 12) {
            Button {
                showAllRecent = true
            } label: {
                HStack(spacing: 4) {
                    Text(section.title)
                        .font(.title2.weight(.semibold))
                    Image(systemName: "chevron.right")
                        .font(.subheadline)
                        .foregroundStyle(.secondary)
                }
                .frame(minHeight: 44)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(section.title)

            GroupedTrackList(Array(section.recentItems.prefix(3))) { play in
                TrackRow(
                    track: play.track,
                    showsArtwork: true,
                    showsMenu: true,
                    trailingText: RelativeDate.format(play.playedAt),
                    playAction: {
                        Task {
                            await model.play(
                                track: play.track,
                                queue: section.recentItems.map(\.track))
                        }
                    },
                    onOpenAlbum: { pushedAlbum = $0 },
                    onOpenArtist: { pushedArtist = $0 })
            }
        }
        .padding(.horizontal, 16)
    }

    // MARK: cards (UIX-3-4 + PLUG-4-1)

    private func cardsSection(_ section: FeedSection) -> some View {
        let cardItems = section.cards.filter { $0.type == "album" || $0.type == "track" }
        let textItems = section.cards.filter { $0.type == "text" }
        return VStack(alignment: .leading, spacing: 12) {
            Text(section.title)
                .font(.title2.weight(.semibold))

            if !cardItems.isEmpty {
                ScrollView(.horizontal, showsIndicators: false) {
                    LazyHStack(spacing: 12) {
                        ForEach(cardItems) { card in
                            FeedCardView(card: card, onPlay: { play(card) })
                        }
                    }
                }
            }
            if !textItems.isEmpty {
                VStack(alignment: .leading, spacing: 8) {
                    ForEach(textItems) { card in
                        FeedTextRow(card: card)
                    }
                }
            }
        }
        .padding(.horizontal, 16)
    }

    /// Запуск из карточки: action с id (track_id/album_id) → play по id;
    /// без id (например, рекомендации last.fm) — поиск по названию/исполнителю.
    private func play(_ card: FeedCard) {
        Task {
            switch card.type {
            case "album":
                if let albumId = card.action?.albumId {
                    if await model.playAlbum(id: albumId) { return }
                }
            case "track":
                if let trackId = card.action?.trackId {
                    if await model.playTrack(id: trackId) { return }
                }
                await playByMetadata(title: card.title ?? "", artist: card.artist ?? "")
            default:
                break
            }
        }
    }

    private func playByMetadata(title: String, artist: String) async {
        if let track = model.tracks.first(where: { $0.title == title && $0.artist == artist }) {
            await model.play(track: track)
            return
        }
        await model.search("\(title) \(artist)")
        if let first = model.searchResults.first {
            await model.play(track: first)
        } else {
            trackNotFound = true
        }
    }
}

/// Карточка ленты (обложка 120×120, Play 40 по центру, подписи) — UIX-3-4.
private struct FeedCardView: View {
    let card: FeedCard
    let onPlay: () -> Void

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
                Text(card.title ?? "")
                    .font(.subheadline.weight(.semibold))
                    .lineLimit(1)
                Text(subtitle)
                    .font(.caption2)
                    .foregroundStyle(.secondary)
                    .lineLimit(2)
            }
            .frame(width: 120, alignment: .leading)
        }
    }

    private var subtitle: String {
        var parts: [String] = []
        if let artist = card.artist, !artist.isEmpty { parts.append(artist) }
        if let extra = card.extra, !extra.isEmpty {
            parts.append(extra)
        } else if let subtitle = card.subtitle, !subtitle.isEmpty {
            parts.append(subtitle)
        }
        return parts.joined(separator: " · ")
    }

    @ViewBuilder
    private var cover: some View {
        if let url = card.artworkURL, url.lowercased().hasPrefix("http") {
            RemoteArtworkView(urlString: url)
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

/// Текстовая полоса ленты (PLUG-4-1): абзац .body, максимум 4 строки, капсула.
private struct FeedTextRow: View {
    let card: FeedCard

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(card.text ?? "")
                .font(.body)
                .lineLimit(4)
                .fixedSize(horizontal: false, vertical: true)
            if let extra = card.extra, !extra.isEmpty {
                Text(extra)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .lineLimit(2)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(12)
        .background(Color(.secondarySystemGroupedBackground))
        .clipShape(RoundedRectangle(cornerRadius: 12))
    }
}
