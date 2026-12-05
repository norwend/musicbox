import SwiftUI

/// Экран «Недавнее» (UIX-3-3): полный список недавно прослушанных треков.
struct AllRecentView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List {
            ForEach(model.recentPlays) { play in
                RecentPlayRow(
                    play: play,
                    queue: model.recentPlays.map(\.track))
            }
        }
        .navigationTitle(L10n.recentlyPlayed)
        .navigationBarTitleDisplayMode(.inline)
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
