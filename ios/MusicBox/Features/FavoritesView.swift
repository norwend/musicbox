import SwiftUI

/// Вкладка «Избранное» (UIX-4): витрина — до 3 последних треков, последний
/// альбом и последний плейлист. Нижняя половина (BUG-12): обе колонки видимы
/// всегда, пустая — некликабельная заглушка с подписью.
struct FavoritesView: View {
    @Environment(AppModel.self) private var model

    @State private var showAllTracks = false
    @State private var showFavoriteAlbums = false
    @State private var showFavoritePlaylists = false

    private var favoritesAreEmpty: Bool {
        model.favTracks.isEmpty && model.favAlbums.isEmpty && model.favPlaylists.isEmpty
    }

    private var recentTracks: [Track] {
        Array(model.favTracks.prefix(3))
    }

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: 24) {
                    // Ошибка toggle избранного — баннером, контент не прячется (BUG-4).
                    if let favoriteError = model.favoriteError {
                        ErrorBanner(
                            message: favoriteError,
                            onClose: { model.clearFavoriteError() })
                    }

                    if !model.favTracks.isEmpty {
                        tracksSection
                    }

                    if !model.favAlbums.isEmpty || !model.favPlaylists.isEmpty {
                        bottomSection
                    }
                }
                .padding(.bottom, 24)
            }
            .navigationTitle(L10n.favorites)
            .navigationDestination(isPresented: $showAllTracks) {
                AllFavoriteTracksView()
            }
            .navigationDestination(isPresented: $showFavoriteAlbums) {
                FavoriteAlbumsView()
            }
            .navigationDestination(isPresented: $showFavoritePlaylists) {
                FavoritePlaylistsView()
            }
            .statusOverlay(
                StatusOverlay(
                    state: model.favoritesState,
                    isEmpty: favoritesAreEmpty,
                    emptyTitle: L10n.noFavorites,
                    emptySystemImage: "heart",
                    emptyDescription: Text(L10n.noFavoritesDescription),
                    retry: { Task { await model.loadFavorites() } },
                    bannerOnNonEmpty: true))
            .task { await model.loadFavorites() }
            .refreshable { await model.loadFavorites() }
        }
    }

    /// UIX-4-2: заголовок «Песни ›» + первые 3 трека из favTracks (порядок не меняем).
    private var tracksSection: some View {
        VStack(alignment: .leading, spacing: 12) {
            Button {
                showAllTracks = true
            } label: {
                sectionHeader(L10n.tracksSection)
            }
            .buttonStyle(.plain)

            VStack(spacing: 8) {
                ForEach(recentTracks) { track in
                    HStack(spacing: 12) {
                        Button {
                            Task { await model.play(track: track, queue: model.favTracks) }
                        } label: {
                            FavoriteTrackRow(track: track)
                        }
                        .buttonStyle(.plain)
                        FavoriteButton(isFavorite: model.isFavorite(kind: "track", id: String(track.id))) {
                            Task { await model.toggleFavorite(kind: "track", id: String(track.id)) }
                        }
                    }
                }
            }
        }
        .padding(.horizontal, 16)
    }

    /// UIX-4-4 (BUG-12): две равные колонки — последний альбом и последний
    /// плейлист. Обе колонки показываются всегда; пустая — заглушка.
    private var bottomSection: some View {
        HStack(alignment: .top, spacing: 16) {
            VStack(alignment: .leading, spacing: 8) {
                Button {
                    showFavoriteAlbums = true
                } label: {
                    sectionHeader(L10n.albums)
                }
                .buttonStyle(.plain)

                if let album = model.favAlbums.first {
                    NavigationLink {
                        AlbumView(album: album)
                    } label: {
                        AlbumTile(
                            album: album,
                            artworkID: model.artworkID(forAlbum: album))
                    }
                    .buttonStyle(.plain)
                } else {
                    albumPlaceholderTile
                }
            }
            .frame(maxWidth: .infinity, alignment: .topLeading)

            VStack(alignment: .leading, spacing: 8) {
                Button {
                    showFavoritePlaylists = true
                } label: {
                    sectionHeader(L10n.playlists)
                }
                .buttonStyle(.plain)

                if let playlist = model.favPlaylists.first {
                    NavigationLink {
                        PlaylistDetailView(playlist: playlist)
                    } label: {
                        playlistTile(playlist)
                    }
                    .buttonStyle(.plain)
                } else {
                    playlistPlaceholderTile
                }
            }
            .frame(maxWidth: .infinity, alignment: .topLeading)
        }
        .padding(.horizontal, 16)
    }

    /// Заголовок секции по §1: `.title2.semibold` + `chevron.right`, кликабельный.
    private func sectionHeader(_ title: String) -> some View {
        HStack(spacing: 4) {
            Text(title)
                .font(.title2.weight(.semibold))
            Image(systemName: "chevron.right")
                .font(.subheadline)
                .foregroundStyle(.secondary)
            Spacer()
        }
        .frame(maxWidth: .infinity, minHeight: 44)
        .contentShape(Rectangle())
    }

    /// Плитка плейлиста UIX-4-4: квадрат-градиент (UIX-9-2) + имя и «N треков».
    private func playlistTile(_ playlist: Playlist) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            GeometryReader { geo in
                PlaylistArtwork(size: geo.size.width, cornerRadius: 12)
            }
            .aspectRatio(1, contentMode: .fit)
            Text(playlist.name)
                .font(.subheadline.weight(.semibold))
                .lineLimit(1)
                .foregroundStyle(.primary)
            Text(L10n.tracksCount(playlist.trackCount))
                .font(.caption)
                .foregroundStyle(.secondary)
        }
    }

    /// BUG-12: заглушка пустой колонки альбомов — квадрат `.quaternary` с
    /// `opticaldisc` и подписью «Нет избранных альбомов»; некликабельна.
    private var albumPlaceholderTile: some View {
        VStack(alignment: .leading, spacing: 6) {
            Rectangle()
                .fill(.quaternary)
                .aspectRatio(1, contentMode: .fit)
                .overlay {
                    Image(systemName: "opticaldisc")
                        .foregroundStyle(.secondary)
                }
                .clipShape(RoundedRectangle(cornerRadius: 12))
            Text(L10n.noFavoriteAlbumsShort)
                .font(.caption)
                .foregroundStyle(.secondary)
        }
    }

    /// BUG-12: заглушка пустой колонки плейлистов — обычный градиент
    /// `PlaylistArtwork` (без обложки) и подпись «Нет избранных плейлистов»;
    /// некликабельна.
    private var playlistPlaceholderTile: some View {
        VStack(alignment: .leading, spacing: 6) {
            GeometryReader { geo in
                PlaylistArtwork(size: geo.size.width, cornerRadius: 12)
            }
            .aspectRatio(1, contentMode: .fit)
            Text(L10n.noFavoritePlaylistsShort)
                .font(.caption)
                .foregroundStyle(.secondary)
        }
    }
}

/// Строка избранного трека (UIX-4-2): обложка 44×44 (r6), название `.body`,
/// исполнитель `.caption .secondary`, `Spacer`; длительность не показывается.
struct FavoriteTrackRow: View {
    @Environment(AppModel.self) private var model
    let track: Track

    var body: some View {
        HStack(spacing: 12) {
            ArtworkView(
                artworkID: model.artworkID(forTrack: track),
                placeholderIcon: "music.note")
                .frame(width: 44, height: 44)
                .clipShape(RoundedRectangle(cornerRadius: 6))
            VStack(alignment: .leading, spacing: 2) {
                Text(track.title)
                    .font(.body)
                    .lineLimit(1)
                Text(track.artist)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
            }
            Spacer()
        }
        .frame(minHeight: 44)
        .contentShape(Rectangle())
    }
}

/// Избранные альбомы (UIX-4-5): сетка альбомов, пусто — CUV, ошибка — баннер.
private struct FavoriteAlbumsView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        ScrollView {
            if model.favAlbums.isEmpty {
                ContentUnavailableView(
                    L10n.noFavoriteAlbums,
                    systemImage: "heart.slash",
                    description: Text(L10n.noFavoriteAlbumsDescription))
                    .padding(.top, 48)
            } else {
                AlbumGrid(albums: model.favAlbums)
                    .padding(.top, 12)
            }
        }
        .navigationTitle(L10n.albums)
        .navigationBarTitleDisplayMode(.inline)
        .safeAreaInset(edge: .top, spacing: 8) { errorBanner }
    }

    @ViewBuilder
    private var errorBanner: some View {
        if let message = model.favoritesState.errorMessage {
            ErrorBanner(
                message: message,
                onRetry: { Task { await model.loadFavorites() } })
        }
    }
}

/// Избранные плейлисты (UIX-4-5): строки с градиент-квадратом, тап → детали.
private struct FavoritePlaylistsView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List {
            ForEach(model.favPlaylists) { playlist in
                HStack(spacing: 12) {
                    NavigationLink {
                        PlaylistDetailView(playlist: playlist)
                    } label: {
                        HStack(spacing: 12) {
                            PlaylistArtwork(size: 56, cornerRadius: 6)
                            VStack(alignment: .leading, spacing: 2) {
                                Text(playlist.name)
                                    .font(.headline)
                                if let description = playlist.description, !description.isEmpty {
                                    Text(description)
                                        .font(.caption)
                                        .foregroundStyle(.secondary)
                                }
                            }
                            Spacer()
                        }
                        .frame(minHeight: 44)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    FavoriteButton(isFavorite: model.isFavorite(kind: "playlist", id: playlist.id)) {
                        Task { await model.toggleFavorite(kind: "playlist", id: playlist.id) }
                    }
                }
            }
        }
        .navigationTitle(L10n.playlists)
        .navigationBarTitleDisplayMode(.inline)
        .statusOverlay(
            StatusOverlay(
                state: model.favoritesState,
                isEmpty: model.favPlaylists.isEmpty,
                emptyTitle: L10n.noFavoritePlaylists,
                emptySystemImage: "heart.slash",
                emptyDescription: Text(L10n.noFavoritePlaylistsDescription),
                retry: { Task { await model.loadFavorites() } },
                bannerOnNonEmpty: true))
    }
}
