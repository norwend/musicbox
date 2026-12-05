import SwiftUI

/// Поиск по библиотеке (`.searchable` + mbcoreSearch) — docs/ios.md §3.
struct SearchView: View {
    @Environment(AppModel.self) private var model
    @State private var query = ""

    private var trimmed: String {
        query.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    var body: some View {
        List(model.searchResults) { track in
            HStack(spacing: 12) {
                Button {
                    Task { await model.play(track: track, queue: model.searchResults) }
                } label: {
                    TrackRow(track: track)
                }
                .buttonStyle(.plain)
                FavoriteButton(isFavorite: model.isFavorite(kind: "track", id: String(track.id))) {
                    Task { await model.toggleFavorite(kind: "track", id: String(track.id)) }
                }
            }
        }
        .navigationTitle(L10n.search)
        .searchable(text: $query, prompt: Text(L10n.search))
        .overlay {
            if trimmed.isEmpty {
                ContentUnavailableView(
                    L10n.search,
                    systemImage: "magnifyingglass",
                    description: Text(L10n.noResultsDescription))
            }
        }
        .statusOverlay(
            StatusOverlay(
                state: trimmed.isEmpty ? .idle : model.searchState,
                isEmpty: !trimmed.isEmpty && model.searchResults.isEmpty,
                emptyTitle: L10n.noResults,
                emptySystemImage: "magnifyingglass",
                emptyDescription: Text(L10n.noResultsDescription),
                retry: { Task { await model.search(query) } },
                bannerOnNonEmpty: true))
        .task(id: query) {
            // Небольшой debounce, чтобы не дёргать сервер на каждый символ.
            try? await Task.sleep(for: .milliseconds(250))
            guard !Task.isCancelled else { return }
            await model.search(query)
        }
    }
}
