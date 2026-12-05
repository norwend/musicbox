import SwiftUI

/// Детальный экран плейлиста (UIX-9-3): градиентная шапка 200 pt, «Играть»,
/// треки UIX-14 со swipe-to-delete; данные — `model.loadPlaylist` (API-1).
struct PlaylistDetailView: View {
    @Environment(AppModel.self) private var model
    let playlist: Playlist

    @State private var detail: PlaylistDetail?
    @State private var loadState: LoadState = .idle
    @State private var pushedAlbum: Album?
    @State private var pushedArtist: Artist?
    @State private var actionError: String?

    private var tracks: [Track] {
        detail?.items ?? []
    }

    private var infoName: String {
        detail?.name ?? playlist.name
    }

    private var infoDescription: String? {
        detail?.description ?? playlist.description
    }

    var body: some View {
        List {
            header
                .listRowInsets(EdgeInsets())
                .listRowBackground(Color.clear)
                .listRowSeparator(.hidden)

            if let first = tracks.first {
                playRow(first: first)
                    .listRowInsets(EdgeInsets())
                    .listRowBackground(Color.clear)
                    .listRowSeparator(.hidden)
            }

            if let actionError {
                ErrorBanner(
                    message: actionError,
                    onClose: { self.actionError = nil })
                    .listRowInsets(EdgeInsets())
                    .listRowBackground(Color.clear)
                    .listRowSeparator(.hidden)
            }
            if let message = loadState.errorMessage {
                ErrorBanner(
                    message: message,
                    onRetry: { Task { await load() } })
                    .listRowInsets(EdgeInsets())
                    .listRowBackground(Color.clear)
                    .listRowSeparator(.hidden)
            }

            if tracks.isEmpty {
                if loadState == .loading && detail == nil {
                    ProgressView()
                        .frame(maxWidth: .infinity)
                        .listRowSeparator(.hidden)
                } else if loadState == .loaded {
                    ContentUnavailableView(
                        L10n.emptyPlaylist,
                        systemImage: "list.bullet",
                        description: nil)
                        .listRowBackground(Color.clear)
                        .listRowSeparator(.hidden)
                }
            } else {
                Section {
                    ForEach(tracks) { track in
                        trackRow(track)
                    }
                    .onDelete(perform: deleteTracks)
                }
            }
        }
        .listStyle(.plain)
        .ignoresSafeArea(edges: .top)
        .navigationBarTitleDisplayMode(.inline)
        .toolbarBackground(.hidden, for: .navigationBar)
        .navigationDestination(item: $pushedAlbum) { AlbumView(album: $0) }
        .navigationDestination(item: $pushedArtist) { ArtistView(artist: $0) }
        .task { await load() }
    }

    /// Шапка UIX-9-3: градиент 200 pt + иконка 40, оверлей ultraThinMaterial (p16).
    private var header: some View {
        ZStack(alignment: .bottom) {
            LinearGradient(
                colors: [
                    Color.accentColor.opacity(0.65),
                    Color.accentColor.opacity(0.25),
                ],
                startPoint: .topLeading,
                endPoint: .bottomTrailing)
                .frame(height: 200)
                .overlay {
                    Image(systemName: "music.note.list")
                        .font(.system(size: 40))
                        .foregroundStyle(.white)
                }
            VStack(alignment: .leading, spacing: 4) {
                Text(infoName)
                    .font(.title.bold())
                if let infoDescription, !infoDescription.isEmpty {
                    Text(infoDescription)
                        .font(.subheadline)
                        .foregroundStyle(.secondary)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(16)
            .background(.ultraThinMaterial)
        }
        .frame(height: 200)
    }

    private func playRow(first: Track) -> some View {
        HStack(spacing: 24) {
            Button {
                Task { await model.play(track: first, queue: tracks) }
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
            Spacer()
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 8)
    }

    private func trackRow(_ track: Track) -> some View {
        HStack(spacing: 12) {
            Button {
                Task { await model.play(track: track, queue: tracks) }
            } label: {
                HStack(spacing: 12) {
                    ArtworkView(
                        artworkID: model.artworkID(forTrack: track),
                        placeholderIcon: "music.note")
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
                        .font(.subheadline)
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
        }
    }

    private func load() async {
        loadState = .loading
        if let loaded = await model.loadPlaylist(id: playlist.id) {
            detail = loaded
            loadState = .loaded
        } else {
            loadState = model.playlistDetailState
        }
    }

    /// Swipe-to-delete без подтверждения (UIX-9-3): после удаления перечитываем
    /// детали и список (счётчик обновляет AppModel.loadPlaylists).
    private func deleteTracks(at offsets: IndexSet) {
        let removed = offsets.map { tracks[$0] }
        Task {
            for track in removed {
                _ = await model.playlistRemoveTrack(
                    playlistId: playlist.id,
                    trackId: track.id)
            }
            await load()
        }
    }
}

private extension L10n {
    /// Ключ `emptyPlaylist` по §17; в текущем каталоге отсутствует, а L10n/xcstrings
    /// по условиям задачи не трогаем — используем localized default.
    static var emptyPlaylist: String {
        String(localized: "emptyPlaylist", defaultValue: "Плейлист пуст")
    }
}
