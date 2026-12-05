import SwiftUI

/// Вкладка «Поиск» (UIX-6): поле всегда сверху; пустой запрос — BrowseLibraryView,
/// непустой — живой поиск с debounce 300 мс и тремя группами результатов.
struct SearchTabView: View {
    @Environment(AppModel.self) private var model
    @State private var query = ""
    @FocusState private var isFocused: Bool

    private var trimmed: String {
        query.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    /// Песни — серверный поиск (mbcore), не более 10 строк.
    private var trackResults: [Track] {
        Array(model.searchResults.prefix(10))
    }

    /// Альбомы — локальный фильтр уже загруженной библиотеки, не более 6 плиток.
    private var albumResults: [Album] {
        Array(
            model.albums
                .filter { $0.title.localizedCaseInsensitiveContains(trimmed) }
                .prefix(6))
    }

    /// Артисты — локальный фильтр, не более 5 строк.
    private var artistResults: [Artist] {
        Array(
            model.artists
                .filter { $0.name.localizedCaseInsensitiveContains(trimmed) }
                .prefix(5))
    }

    private var noResults: Bool {
        trackResults.isEmpty && albumResults.isEmpty && artistResults.isEmpty
    }

    var body: some View {
        NavigationStack {
            VStack(spacing: 0) {
                HStack(spacing: 8) {
                    Image(systemName: "magnifyingglass")
                        .foregroundStyle(.secondary)
                    TextField(L10n.searchPlaceholder, text: $query)
                        .textFieldStyle(.roundedBorder)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                        .focused($isFocused)
                }
                .padding(.horizontal, 16)
                .padding(.top, 8)

                if trimmed.isEmpty {
                    BrowseLibraryView()
                } else {
                    results
                }
            }
            .navigationTitle(L10n.search)
            .navigationDestination(for: Album.self) { album in
                AlbumView(album: album)
            }
            .navigationDestination(for: Artist.self) { artist in
                ArtistView(artist: artist)
            }
        }
        .onAppear { isFocused = true }
        .task(id: query) {
            // Debounce 300 мс: каждый новый символ отменяет предыдущую задачу (UIX-6-3).
            let text = trimmed
            guard !text.isEmpty else { return }
            try? await Task.sleep(for: .milliseconds(300))
            guard !Task.isCancelled else { return }
            await model.search(text)
            // Локальные группы (альбомы/артисты) требуют загруженной библиотеки.
            if model.albumsState != .loaded {
                await model.loadAlbums()
            }
            if model.artistsState != .loaded {
                await model.loadArtists()
            }
        }
    }

    @ViewBuilder
    private var results: some View {
        if model.searchState.isLoading && noResults {
            ProgressView()
                .frame(maxWidth: .infinity, maxHeight: .infinity)
        } else if noResults && model.searchState == .loaded {
            ContentUnavailableView(
                L10n.searchNothing,
                systemImage: "magnifyingglass",
                description: Text(L10n.searchNothingDescription))
        } else {
            ScrollView {
                VStack(alignment: .leading, spacing: 24) {
                    if !trackResults.isEmpty {
                        tracksSection
                            .padding(.horizontal, 16)
                    }
                    if !albumResults.isEmpty {
                        albumsSection
                    }
                    if !artistResults.isEmpty {
                        artistsSection
                            .padding(.horizontal, 16)
                    }
                }
                .padding(.bottom, 24)
            }
            // Ошибка поиска — баннер UIX-13 с «Повторить», строки не перекрываются.
            .safeAreaInset(edge: .top, spacing: 0) {
                if let message = model.searchState.errorMessage {
                    ErrorBanner(
                        message: message,
                        onRetry: { Task { await model.search(trimmed) } })
                }
            }
        }
    }

    private var tracksSection: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(L10n.tracksSection)
                .font(.title2.weight(.semibold))
            VStack(spacing: 0) {
                ForEach(trackResults) { track in
                    Button {
                        Task { await model.play(track: track, queue: model.searchResults) }
                    } label: {
                        SearchTrackRow(
                            track: track,
                            artworkID: model.artworkID(forTrack: track))
                    }
                    .buttonStyle(.plain)
                }
            }
        }
    }

    private var albumsSection: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(L10n.albums)
                .font(.title2.weight(.semibold))
                .padding(.horizontal, 16)
            // AlbumGrid сам добавляет .padding(.horizontal).
            AlbumGrid(albums: albumResults)
        }
    }

    private var artistsSection: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(L10n.artists)
                .font(.title2.weight(.semibold))
            VStack(spacing: 0) {
                ForEach(artistResults) { artist in
                    NavigationLink {
                        ArtistView(artist: artist)
                    } label: {
                        HStack(spacing: 12) {
                            Circle()
                                .fill(.quaternary)
                                .frame(width: 44, height: 44)
                                .overlay {
                                    Image(systemName: "music.mic")
                                        .foregroundStyle(.secondary)
                                }
                            Text(artist.name)
                                .font(.body)
                                .foregroundStyle(.primary)
                            Spacer()
                        }
                        .frame(minHeight: 44)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                }
            }
        }
    }
}

/// Строка трека UIX-14 «компакт» для результатов поиска: обложка + название +
/// исполнитель + длительность, БЕЗ сердечка и ⋮.
private struct SearchTrackRow: View {
    let track: Track
    let artworkID: String?

    var body: some View {
        HStack(spacing: 12) {
            ArtworkView(artworkID: artworkID, placeholderIcon: "music.note")
                .frame(width: 44, height: 44)
                .clipShape(RoundedRectangle(cornerRadius: 6))
            VStack(alignment: .leading, spacing: 2) {
                Text(track.title)
                    .font(.body)
                    .lineLimit(1)
                Text(track.artist)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
            }
            Spacer()
            Text(DurationFormat.string(track.duration))
                .font(.subheadline.monospacedDigit())
                .foregroundStyle(.secondary)
        }
        .frame(minHeight: 44)
        .contentShape(Rectangle())
    }
}
