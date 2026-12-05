import SwiftUI

/// Экран «Плейлисты» (UIX-9-1): список плейлистов с градиент-плиткой, создание
/// через «+»; тап по строке → PlaylistDetailView.
struct PlaylistsView: View {
    @Environment(AppModel.self) private var model
    @State private var showNewPlaylist = false

    var body: some View {
        List {
            ForEach(model.playlists) { playlist in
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
                            Label("\(playlist.trackCount)", systemImage: "music.note")
                                .font(.subheadline)
                                .foregroundStyle(.secondary)
                                .accessibilityLabel(L10n.tracksCount(playlist.trackCount))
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
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                Button {
                    showNewPlaylist = true
                } label: {
                    Image(systemName: "plus")
                }
                .accessibilityLabel(L10n.newPlaylist)
            }
        }
        .sheet(isPresented: $showNewPlaylist) {
            NewPlaylistSheet(onCreated: nil)
        }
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
