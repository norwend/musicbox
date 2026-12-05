import SwiftUI

/// Все треки сервера — отсюда отмечаем избранное.
struct AllTracksView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List(model.tracks) { track in
            HStack(spacing: 12) {
                Button {
                    Task { await model.play(track: track, queue: model.tracks) }
                } label: {
                    TrackRow(track: track)
                }
                .buttonStyle(.plain)
                FavoriteButton(isFavorite: model.isFavorite(kind: "track", id: String(track.id))) {
                    Task { await model.toggleFavorite(kind: "track", id: String(track.id)) }
                }
            }
        }
        .navigationTitle(L10n.tracksSection)
        .statusOverlay(
            StatusOverlay(
                state: model.tracksState,
                isEmpty: model.tracks.isEmpty,
                emptyTitle: L10n.noTracks,
                emptySystemImage: "music.note.list",
                emptyDescription: Text(L10n.noAlbumsDescription),
                retry: { Task { await model.loadTracks() } },
                bannerOnNonEmpty: true))
        .task {
            await model.loadTracks()
            await model.loadFavorites()
        }
        .refreshable {
            await model.loadTracks()
            await model.loadFavorites()
        }
    }
}
