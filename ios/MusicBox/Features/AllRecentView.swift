import SwiftUI

/// Экран «Недавнее» (UIX-3-3): полный список недавно прослушанных треков
/// строками UIX-14-v2 (обложка, дата, ⋮; без номера и длительности).
struct AllRecentView: View {
    @Environment(AppModel.self) private var model
    @State private var pushedAlbum: Album?
    @State private var pushedArtist: Artist?

    var body: some View {
        List {
            ForEach(model.recentPlays) { play in
                TrackRow(
                    track: play.track,
                    showsArtwork: true,
                    showsMenu: true,
                    trailingText: RelativeDate.format(play.playedAt),
                    playAction: {
                        Task {
                            await model.play(
                                track: play.track,
                                queue: model.recentPlays.map(\.track))
                        }
                    },
                    onOpenAlbum: { pushedAlbum = $0 },
                    onOpenArtist: { pushedArtist = $0 })
            }
        }
        .listStyle(.insetGrouped)
        .navigationTitle(L10n.recentlyPlayed)
        .navigationBarTitleDisplayMode(.inline)
        .navigationDestination(item: $pushedAlbum) { AlbumView(album: $0) }
        .navigationDestination(item: $pushedArtist) { ArtistView(artist: $0) }
        .statusOverlay(
            StatusOverlay(
                state: model.recentPlaysState,
                isEmpty: model.recentPlays.isEmpty,
                emptyTitle: L10n.feedEmpty,
                emptySystemImage: "clock",
                emptyDescription: Text(L10n.feedEmptyDescription),
                retry: { Task { await model.loadRecentPlays() } },
                bannerOnNonEmpty: true))
        .refreshable { await model.loadRecentPlays() }
    }
}
