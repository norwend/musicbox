import SwiftUI

/// Все избранные песни (UIX-4-3): `List` строк UIX-14-v2, refresh, пусто/ошибка.
struct AllFavoriteTracksView: View {
    @Environment(AppModel.self) private var model
    @State private var pushedAlbum: Album?
    @State private var pushedArtist: Artist?

    var body: some View {
        List {
            ForEach(model.favTracks) { track in
                TrackRow(
                    track: track,
                    showsArtwork: true,
                    showsDuration: true,
                    showsFavorite: true,
                    showsMenu: true,
                    playAction: {
                        Task { await model.play(track: track, queue: model.favTracks) }
                    },
                    onOpenAlbum: { pushedAlbum = $0 },
                    onOpenArtist: { pushedArtist = $0 })
            }
        }
        .listStyle(.insetGrouped)
        .navigationTitle(L10n.tracksSection)
        .navigationBarTitleDisplayMode(.inline)
        .navigationDestination(item: $pushedAlbum) { AlbumView(album: $0) }
        .navigationDestination(item: $pushedArtist) { ArtistView(artist: $0) }
        .statusOverlay(
            StatusOverlay(
                state: model.favoritesState,
                isEmpty: model.favTracks.isEmpty,
                emptyTitle: L10n.noFavoriteTracks,
                emptySystemImage: "heart",
                emptyDescription: Text(L10n.noFavoriteTracksDescription),
                retry: { Task { await model.loadFavorites() } },
                bannerOnNonEmpty: true))
        .refreshable { await model.loadFavorites() }
        .task { await model.loadFavorites() }
    }
}
