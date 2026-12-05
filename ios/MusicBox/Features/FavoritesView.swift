import SwiftUI

/// Вкладка «Избранное»: избранные треки + переходы к избранным альбомам/плейлистам.
/// Стандартная компоновка `List` вместо хрупкого GeometryReader (docs/audit/ui.md F2).
struct FavoritesView: View {
    @Environment(AppModel.self) private var model

    @State private var pushedAlbum: Album?
    @State private var pushedArtist: Artist?
    @State private var actionError: String?

    private var favoritesAreEmpty: Bool {
        model.favTracks.isEmpty && model.favAlbums.isEmpty && model.favPlaylists.isEmpty
    }

    var body: some View {
        NavigationStack {
            List {
                // Локальный баннер UIX-13 (например, albumNotFound из меню ⋮).
                if let actionError {
                    Section {
                        ErrorBanner(
                            message: actionError,
                            onClose: { self.actionError = nil })
                            .listRowInsets(EdgeInsets())
                            .listRowBackground(Color.clear)
                            .listRowSeparator(.hidden)
                    }
                }

                // Ошибка toggle избранного — баннер первой секцией, контент не прячется (BUG-4).
                if let favoriteError = model.favoriteError {
                    Section {
                        ErrorBanner(
                            message: favoriteError,
                            onClose: { model.clearFavoriteError() })
                            .listRowInsets(EdgeInsets())
                            .listRowBackground(Color.clear)
                            .listRowSeparator(.hidden)
                    }
                }

                // Пустой список песен не показывает секцию: единственная надпись — overlay (BUG-4-A).
                if !model.favTracks.isEmpty {
                    Section(L10n.tracksSection) {
                        ForEach(model.favTracks) { track in
                            HStack(spacing: 12) {
                                Button {
                                    Task { await model.play(track: track, queue: model.favTracks) }
                                } label: {
                                    TrackRow(track: track)
                                }
                                .buttonStyle(.plain)
                                TrackMenuButton(
                                    track: track,
                                    onOpenAlbum: { pushedAlbum = $0 },
                                    onOpenArtist: { pushedArtist = $0 },
                                    onError: { actionError = $0 })
                                FavoriteButton(isFavorite: model.isFavorite(kind: "track", id: String(track.id))) {
                                    Task { await model.toggleFavorite(kind: "track", id: String(track.id)) }
                                }
                            }
                        }
                    }
                }

                Section {
                    NavigationLink {
                        FavoriteAlbumsView()
                    } label: {
                        Label(L10n.albums, systemImage: "opticaldisc")
                    }
                    NavigationLink {
                        FavoritePlaylistsView()
                    } label: {
                        Label(L10n.playlists, systemImage: "list.bullet")
                    }
                }
            }
            .navigationTitle(L10n.favorites)
            .navigationDestination(item: $pushedAlbum) { AlbumView(album: $0) }
            .navigationDestination(item: $pushedArtist) { ArtistView(artist: $0) }
            .statusOverlay(
                StatusOverlay(
                    state: model.favoritesState,
                    isEmpty: favoritesAreEmpty,
                    emptyTitle: L10n.noFavoriteTracks,
                    emptySystemImage: "heart",
                    emptyDescription: Text(L10n.noFavoriteTracksDescription),
                    retry: { Task { await model.loadFavorites() } },
                    bannerOnNonEmpty: true))
            .task { await model.loadFavorites() }
            .refreshable { await model.loadFavorites() }
        }
    }
}

/// Избранные альбомы.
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
    }
}

/// Избранные плейлисты.
private struct FavoritePlaylistsView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List(model.favPlaylists) { playlist in
            HStack(spacing: 12) {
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
                Text(L10n.tracksCount(playlist.trackCount))
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
                FavoriteButton(isFavorite: model.isFavorite(kind: "playlist", id: playlist.id)) {
                    Task { await model.toggleFavorite(kind: "playlist", id: playlist.id) }
                }
            }
        }
        .navigationTitle(L10n.playlists)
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
