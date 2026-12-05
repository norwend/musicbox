import SwiftUI

/// Все избранные песни (UIX-4-3): `List` строк UIX-4-2, refresh, пусто/ошибка.
struct AllFavoriteTracksView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List {
            ForEach(model.favTracks) { track in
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
        .navigationTitle(L10n.tracksSection)
        .navigationBarTitleDisplayMode(.inline)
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
