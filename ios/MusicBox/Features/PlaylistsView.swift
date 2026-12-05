import SwiftUI

/// Экран «Плейлисты»: плейлисты с сервера (имя + число треков).
struct PlaylistsView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List(model.playlists) { playlist in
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
                Label("\(playlist.trackCount)", systemImage: "music.note")
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
                    .accessibilityLabel(L10n.tracksCount(playlist.trackCount))
                FavoriteButton(isFavorite: model.isFavorite(kind: "playlist", id: playlist.id)) {
                    Task { await model.toggleFavorite(kind: "playlist", id: playlist.id) }
                }
            }
        }
        .navigationTitle(L10n.playlists)
        .statusOverlay(
            StatusOverlay(
                state: model.playlistsState,
                isEmpty: model.playlists.isEmpty,
                emptyTitle: L10n.noPlaylists,
                emptySystemImage: "list.bullet",
                emptyDescription: Text(L10n.noPlaylistsDescription),
                retry: { Task { await model.loadPlaylists() } },
                bannerOnNonEmpty: true))
        .task {
            await model.loadPlaylists()
            await model.loadFavorites()
        }
        .refreshable {
            await model.loadPlaylists()
            await model.loadFavorites()
        }
    }
}
