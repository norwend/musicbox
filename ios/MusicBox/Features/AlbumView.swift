import SwiftUI

/// Альбом: обложка-герой с параллаксом, заголовок/исполнитель/год, список треков
/// (docs/ios.md §3, docs/ui-and-shaders.md §2 пп.1,4,5).
struct AlbumView: View {
    @Environment(AppModel.self) private var model
    let album: Album

    @State private var detail: AlbumDetail?
    @State private var loadState: LoadState = .idle
    @State private var showError = false
    @State private var pushedAlbum: Album?
    @State private var pushedArtist: Artist?
    @State private var actionError: String?

    private let heroHeight: CGFloat = 300

    var body: some View {
        ScrollView {
            VStack(spacing: 0) {
                heroHeader

                // Локальный баннер UIX-13 (например, albumNotFound из меню ⋮).
                if let actionError {
                    ErrorBanner(
                        message: actionError,
                        onClose: { self.actionError = nil })
                        .padding(.vertical, 8)
                }

                if let detail {
                    actionsRow(detail)

                    if detail.tracks.isEmpty {
                        ContentUnavailableView(
                            L10n.noTracks,
                            systemImage: "music.note.list",
                            description: Text(L10n.noTracksDescription))
                            .padding(.top, 32)
                    } else {
                        tracksSection(detail)
                    }
                }
            }
        }
        .ignoresSafeArea(edges: .top)
        .coordinateSpace(name: "album-scroll")
        .navigationTitle(album.title)
        .navigationBarTitleDisplayMode(.inline)
        .toolbarBackground(.hidden, for: .navigationBar)
        .navigationDestination(item: $pushedAlbum) { AlbumView(album: $0) }
        .navigationDestination(item: $pushedArtist) { ArtistView(artist: $0) }
        .task { await load() }
        .overlay {
            if loadState == .loading && detail == nil {
                ProgressView()
            }
        }
        .alert(L10n.error, isPresented: $showError) {
            Button(L10n.ok, role: .cancel) {}
        } message: {
            Text(loadState.errorMessage ?? "")
        }
    }

    private var artworkID: String? {
        let hasCover = (detail?.coverUrl ?? album.coverUrl) != nil
        return hasCover ? String(album.id) : nil
    }

    private var heroHeader: some View {
        GeometryReader { geo in
            let minY = geo.frame(in: .named("album-scroll")).minY
            ArtworkView(artworkID: artworkID, placeholderIcon: "opticaldisc")
                .frame(width: geo.size.width, height: heroHeight)
                .offset(y: minY > 0 ? -minY : 0)
                .scaleEffect(minY > 0 ? 1 + minY / max(heroHeight, 1) : 1, anchor: .top)
                .clipped()
                .overlay(alignment: .bottom) {
                    VStack(alignment: .leading, spacing: 4) {
                        Text(album.title)
                            .font(.title.bold())
                        Text("\(album.artist) · \(album.year)")
                            .font(.subheadline)
                            .foregroundStyle(.secondary)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(16)
                    .background(.ultraThinMaterial)
                }
        }
        .frame(height: heroHeight)
    }

    /// Строка действий UIX-7 / REMARK-2 под шапкой: «Играть» (круг 56×56),
    /// «Перемешать», сердечко альбома. Вся работа — через AppModel/PlayerState.
    private func actionsRow(_ detail: AlbumDetail) -> some View {
        HStack(spacing: 24) {
            if let first = detail.tracks.first {
                Button {
                    Task { await model.play(track: first, queue: detail.tracks) }
                } label: {
                    Circle()
                        .fill(.tint)
                        .frame(width: 56, height: 56)
                        .overlay {
                            Image(systemName: "play.fill")
                                .foregroundStyle(.white)
                        }
                }
                .buttonStyle(.plain)
                .accessibilityLabel(L10n.play)
            }

            Button {
                Task { await model.playShuffle(detail.tracks) }
            } label: {
                Image(systemName: "shuffle")
                    .font(.title2)
            }
            .buttonStyle(.plain)
            .frame(minWidth: 44, minHeight: 44)

            Spacer()

            FavoriteButton(isFavorite: model.isFavorite(kind: "album", id: String(album.id))) {
                Task { await model.toggleFavorite(kind: "album", id: String(album.id)) }
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 8)
    }

    private func tracksSection(_ detail: AlbumDetail) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack {
                Text(L10n.tracksSection)
                    .font(.headline)
                Spacer()
                Text(L10n.tracksCount(detail.tracks.count))
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            }
            .padding(.horizontal)
            .padding(.vertical, 8)

            ForEach(detail.tracks) { track in
                HStack(spacing: 12) {
                    Button {
                        Task { await model.play(track: track, queue: detail.tracks) }
                    } label: {
                        HStack(spacing: 12) {
                            Text(String(format: "%02d", Int32(track.trackNo)))
                                .monospacedDigit()
                                .foregroundStyle(.secondary)
                                .frame(width: 28, alignment: .trailing)
                            VStack(alignment: .leading, spacing: 2) {
                                Text(track.title)
                                    .font(.body)
                                    .foregroundStyle(.primary)
                                Text(track.artist)
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                            }
                            Spacer()
                            Text(DurationFormat.string(track.duration))
                                .monospacedDigit()
                                .foregroundStyle(.secondary)
                        }
                        .frame(minHeight: 44)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    TrackMenuButton(
                        track: track,
                        onOpenAlbum: { pushedAlbum = $0 },
                        onOpenArtist: { pushedArtist = $0 },
                        onError: { actionError = $0 })
                    FavoriteButton(isFavorite: model.isFavorite(kind: "track", id: String(track.id))) {
                        Task { await model.toggleFavorite(kind: "track", id: String(track.id)) }
                    }
                }
                .padding(.horizontal)
                .padding(.vertical, 4)
            }
        }
        .padding(.top, 8)
    }

    private func load() async {
        guard detail == nil else { return }
        loadState = .loading
        do {
            detail = try await model.client.album(id: album.id)
            loadState = .loaded
        } catch {
            loadState = .failed(L10n.message(for: error))
            showError = true
        }
    }
}
