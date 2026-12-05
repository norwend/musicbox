import SwiftUI

/// BrowseLibraryView (бывший LibraryView): сетки альбомов/артистов/годов/жанров +
/// сегменты. Показывается вкладкой «Поиск» при пустом запросе (UIX-6-2).
struct BrowseLibraryView: View {
    @Environment(AppModel.self) private var model

    enum Segment: String, CaseIterable, Identifiable {
        case albums, artists, years, genres
        var id: String { rawValue }

        var title: String {
            switch self {
            case .albums: return L10n.albums
            case .artists: return L10n.artists
            case .years: return L10n.years
            case .genres: return L10n.genres
            }
        }
    }

    @State private var segment: Segment = .albums

    var body: some View {
        ScrollView {
            Picker(L10n.library, selection: $segment) {
                ForEach(Segment.allCases) { segment in
                    Text(segment.title).tag(segment)
                }
            }
            .pickerStyle(.segmented)
            .padding(.horizontal)
            .padding(.bottom, 4)

            content
        }
        .navigationTitle(L10n.search)
        .task { await model.loadAlbums() }
        .task(id: segment) {
            if segment == .artists {
                await model.loadArtists()
            }
        }
        .refreshable {
            await model.loadAlbums()
            await model.loadArtists()
        }
    }

    @ViewBuilder
    private var content: some View {
        switch segment {
        case .albums:
            AlbumGrid(albums: model.albums)
                .statusOverlay(
                    StatusOverlay(
                        state: model.albumsState,
                        isEmpty: model.albums.isEmpty,
                        emptyTitle: L10n.noAlbums,
                        emptySystemImage: "opticaldisc",
                        emptyDescription: Text(L10n.noAlbumsDescription),
                        retry: { Task { await model.loadAlbums() } },
                        bannerOnNonEmpty: true))
        case .artists:
            artistsGrid
                .statusOverlay(
                    StatusOverlay(
                        state: model.artistsState,
                        isEmpty: model.artists.isEmpty,
                        emptyTitle: L10n.noArtists,
                        emptySystemImage: "music.mic",
                        emptyDescription: Text(L10n.noArtistsDescription),
                        retry: { Task { await model.loadArtists() } },
                        bannerOnNonEmpty: true))
        case .years:
            yearsGrid
        case .genres:
            genresGrid
        }
    }

    private var artistsGrid: some View {
        LazyVGrid(columns: [GridItem(.adaptive(minimum: 120), spacing: 16)], spacing: 20) {
            ForEach(model.artists) { artist in
                NavigationLink {
                    ArtistView(artist: artist)
                } label: {
                    VStack(spacing: 8) {
                        Circle()
                            .fill(.quaternary)
                            .frame(width: 88, height: 88)
                            .overlay {
                                Image(systemName: "music.mic")
                                    .font(.title2)
                                    .foregroundStyle(.secondary)
                            }
                        Text(artist.name)
                            .font(.subheadline)
                            .lineLimit(1)
                            .foregroundStyle(.primary)
                    }
                }
                .buttonStyle(.plain)
            }
        }
        .padding(.horizontal)
    }

    private var yearsGrid: some View {
        let years = uniqueYears()
        return LazyVGrid(columns: [GridItem(.adaptive(minimum: 120), spacing: 16)], spacing: 16) {
            ForEach(years, id: \.self) { year in
                NavigationLink {
                    FilteredAlbumsView(
                        title: String(year),
                        albums: model.albums.filter { $0.year == year })
                } label: {
                    tileLabel(String(year), icon: "calendar")
                }
                .buttonStyle(.plain)
            }
        }
        .padding(.horizontal)
    }

    private var genresGrid: some View {
        let genres = uniqueGenres()
        return LazyVGrid(columns: [GridItem(.adaptive(minimum: 140), spacing: 16)], spacing: 16) {
            ForEach(genres, id: \.self) { genre in
                NavigationLink {
                    FilteredAlbumsView(
                        title: genre,
                        albums: model.albums.filter { $0.genre == genre })
                } label: {
                    tileLabel(genre, icon: "tag")
                }
                .buttonStyle(.plain)
            }
        }
        .padding(.horizontal)
    }

    private func tileLabel(_ text: String, icon: String) -> some View {
        RoundedRectangle(cornerRadius: 12)
            .fill(.quaternary)
            .frame(height: 88)
            .overlay {
                VStack(spacing: 6) {
                    Image(systemName: icon)
                        .foregroundStyle(.secondary)
                    Text(text)
                        .font(.subheadline.weight(.medium))
                        .lineLimit(1)
                        .foregroundStyle(.primary)
                }
                .padding(.horizontal, 8)
            }
    }

    private func uniqueYears() -> [Int] {
        Array(Set(model.albums.map(\.year))).sorted(by: >)
    }

    private func uniqueGenres() -> [String] {
        let genres = Set(model.albums.map(\.genre).filter { !$0.isEmpty })
        return genres.sorted()
    }
}

/// Список альбомов, отфильтрованный по году/жанру.
private struct FilteredAlbumsView: View {
    let title: String
    let albums: [Album]

    var body: some View {
        ScrollView {
            if albums.isEmpty {
                ContentUnavailableView(
                    L10n.noAlbums,
                    systemImage: "opticaldisc",
                    description: Text(L10n.noAlbumsDescription))
                    .padding(.top, 48)
            } else {
                AlbumGrid(albums: albums)
                    .padding(.top, 12)
            }
        }
        .navigationTitle(title)
        .navigationBarTitleDisplayMode(.inline)
    }
}
