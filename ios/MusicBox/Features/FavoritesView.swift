import SwiftUI

/// Вкладка «Избранное»: избранные треки + переходы к избранным альбомам/плейлистам.
/// Стандартная компоновка `List` вместо хрупкого GeometryReader (docs/audit/ui.md F2).
struct FavoritesView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        NavigationStack {
            List {
                Section(L10n.tracksSection) {
                    if model.favTracks.isEmpty {
                        ContentUnavailableView(
                            L10n.noFavoriteTracks,
                            systemImage: "heart.slash",
                            description: Text(L10n.noFavoriteTracksDescription))
                            .listRowBackground(Color.clear)
                    } else {
                        ForEach(model.favTracks) { track in
                            HStack(spacing: 12) {
                                Button {
                                    Task { await model.play(track: track, queue: model.favTracks) }
                                } label: {
                                    TrackRow(track: track)
                                }
                                .buttonStyle(.plain)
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
            .navigationDestination(for: Album.self) { album in
                AlbumView(album: album)
            }
            .overlay {
                StatusOverlay(
                    state: model.favoritesState,
                    isEmpty: model.favTracks.isEmpty
                        && model.favAlbums.isEmpty
                        && model.favPlaylists.isEmpty,
                    emptyTitle: L10n.noFavoriteTracks,
                    emptySystemImage: "heart",
                    emptyDescription: Text(L10n.noFavoriteTracksDescription))
            }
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
        .overlay {
            StatusOverlay(
                state: model.favoritesState,
                isEmpty: model.favPlaylists.isEmpty,
                emptyTitle: L10n.noFavoritePlaylists,
                emptySystemImage: "heart.slash",
                emptyDescription: Text(L10n.noFavoritePlaylistsDescription))
        }
    }
}
