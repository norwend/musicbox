import SwiftUI

/// Экран альбома (UIX-7): системная кнопка «назад», статичная обложка (BUG-10),
/// название/исполнитель/год, строка действий и треки в варианте UIX-14 «альбом».
struct AlbumView: View {
    @Environment(AppModel.self) private var model
    let album: Album

    @State private var detail: AlbumDetail?
    @State private var loadState: LoadState = .idle
    @State private var pushedAlbum: Album?
    @State private var pushedArtist: Artist?
    @State private var actionError: String?

    var body: some View {
        GeometryReader { geo in
            ScrollView {
                VStack(spacing: 0) {
                    coverSection(width: geo.size.width)

                    VStack(spacing: 0) {
                        Text(album.title)
                            .font(.title.bold())
                            .multilineTextAlignment(.center)
                            .padding(.horizontal, 16)
                            .padding(.top, 16)

                        Button {
                            pushedArtist = artistForAlbum()
                        } label: {
                            Text(album.artist)
                                .font(.body)
                                .foregroundStyle(.tint)
                                .frame(maxWidth: .infinity, minHeight: 44)
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .padding(.top, 4)

                        Text(String(album.year))
                            .font(.caption)
                            .foregroundStyle(.secondary)
                            .padding(.top, 2)
                    }

                    // Локальные баннеры UIX-13 (albumNotFound из меню ⋮ / ошибка загрузки).
                    if let actionError {
                        ErrorBanner(
                            message: actionError,
                            onClose: { self.actionError = nil })
                            .padding(.vertical, 8)
                    }
                    if let loadError = loadState.errorMessage, detail == nil {
                        ErrorBanner(
                            message: loadError,
                            onRetry: { Task { await load() } })
                            .padding(.vertical, 8)
                    }

                    if let detail {
                        actionsRow(detail)

                        if detail.tracks.isEmpty {
                            ContentUnavailableView(
                                L10n.noTracks,
                                systemImage: "music.note.list",
                                description: Text(L10n.noTracksDescription))
                                .padding(.top, 32)
                        } else {
                            tracksSection(detail)
                        }
                    }
                }
            }
            .navigationBarTitleDisplayMode(.inline)
            .toolbarBackground(.hidden, for: .navigationBar)
            .navigationDestination(item: $pushedAlbum) { AlbumView(album: $0) }
            .navigationDestination(item: $pushedArtist) { ArtistView(artist: $0) }
            .task { await load() }
            .overlay {
                if loadState == .loading && detail == nil {
                    ProgressView()
                }
            }
        }
    }

    private var artworkID: String? {
        let hasCover = (detail?.coverUrl ?? album.coverUrl) != nil
        return hasCover ? String(album.id) : nil
    }

    private func artistForAlbum() -> Artist {
        model.artists.first { $0.name == album.artist }
            ?? Artist(id: 0, name: album.artist)
    }

    /// Обложка UIX-7: статичная (BUG-10), ширина окна − 32, квадрат, r8 continuous, тень.
    private func coverSection(width: CGFloat) -> some View {
        let side = max(width - 32, 1)
        return ArtworkView(artworkID: artworkID, placeholderIcon: "opticaldisc")
            .frame(width: side, height: side)
            .clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
            .frame(maxWidth: .infinity)
            .shadow(color: .black.opacity(0.25), radius: 24, y: 12)
            .frame(height: side)
    }

    /// Строка действий UIX-7: «Играть» (круг 56×56), «Перемешать», сердечко альбома.
    private func actionsRow(_ detail: AlbumDetail) -> some View {
        HStack(spacing: 24) {
            if let first = detail.tracks.first {
                Button {
                    Task { await model.play(track: first, queue: detail.tracks) }
                } label: {
                    Circle()
                        .fill(.tint)
                        .frame(width: 56, height: 56)
                        .overlay {
                            Image(systemName: "play.fill")
                                .foregroundStyle(.white)
                        }
                }
                .buttonStyle(.plain)
                .accessibilityLabel(L10n.play)
            }

            Button {
                Task { await model.playShuffle(detail.tracks) }
            } label: {
                Image(systemName: "shuffle")
                    .font(.title2)
            }
            .buttonStyle(.plain)
            .frame(minWidth: 44, minHeight: 44)

            Spacer()

            FavoriteButton(isFavorite: model.isFavorite(kind: "album", id: String(album.id))) {
                Task { await model.toggleFavorite(kind: "album", id: String(album.id)) }
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 8)
    }

    private func tracksSection(_ detail: AlbumDetail) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack {
                Text(L10n.tracksSection)
                    .font(.title2.weight(.semibold))
                Spacer()
                Text(L10n.tracksCount(detail.tracks.count))
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            }
            .padding(.horizontal)
            .padding(.vertical, 8)

            ForEach(detail.tracks) { track in
                HStack(spacing: 12) {
                    Button {
                        Task { await model.play(track: track, queue: detail.tracks) }
                    } label: {
                        HStack(spacing: 12) {
                            Text(String(format: "%02d", Int32(track.trackNo)))
                                .monospacedDigit()
                                .foregroundStyle(.secondary)
                                .frame(width: 28, alignment: .trailing)
                            VStack(alignment: .leading, spacing: 2) {
                                Text(track.title)
                                    .font(.body)
                                    .foregroundStyle(.primary)
                                Text(track.artist)
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                            }
                            Spacer()
                            Text(DurationFormat.string(track.duration))
                                .monospacedDigit()
                                .foregroundStyle(.secondary)
                        }
                        .frame(minHeight: 44)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    FavoriteButton(isFavorite: model.isFavorite(kind: "track", id: String(track.id))) {
                        Task { await model.toggleFavorite(kind: "track", id: String(track.id)) }
                    }
                    TrackMenuButton(
                        track: track,
                        onOpenAlbum: { pushedAlbum = $0 },
                        onOpenArtist: { pushedArtist = $0 },
                        onError: { actionError = $0 })
                }
                .padding(.horizontal)
                .padding(.vertical, 4)
            }
        }
        .padding(.top, 8)
    }

    private func load() async {
        guard detail == nil else { return }
        loadState = .loading
        do {
            detail = try await model.client.album(id: album.id)
            loadState = .loaded
        } catch {
            loadState = .failed(L10n.message(for: error))
        }
    }
}
