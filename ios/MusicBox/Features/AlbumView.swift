import SwiftUI

/// Экран альбома (UIX-7): системная кнопка «назад», статичная обложка (BUG-10),
/// название/исполнитель/год, строка действий и треки в варианте UIX-14 «альбом».
struct AlbumView: View {
    @Environment(AppModel.self) private var model
    let album: Album

    @State private var detail: AlbumDetail?
    @State private var loadState: LoadState = .idle
    @State private var pushedAlbum: Album?
    @State private var pushedArtist: Artist?
    @State private var actionError: String?

    var body: some View {
        GeometryReader { geo in
            List {
                // UIX-14-v2: шапка — отдельная Section с прозрачным фоном и без
                // строковых инсетов; список треков — следующая Section.
                // BUG-10 follow-up 5: List(.insetGrouped) клипует верхние углы
                // Section своим радиусом (~26 pt), поэтому обложка, начинавшаяся
                // в y=0, получала сверху чужой радиус. Верхний инсет 16 pt уводит
                // обложку из-под скруглённого края секции — все четыре угла даёт
                // собственный clipShape r8 у ArtworkView.
                Section {
                    header(width: geo.size.width)
                        .padding(.top, 16)
                        .listRowSeparator(.hidden)
                }
                .listRowInsets(EdgeInsets())
                .listRowBackground(Color.clear)

                if let detail, !detail.tracks.isEmpty {
                    Section {
                        ForEach(detail.tracks) { track in
                            TrackRow(
                                track: track,
                                showsNumber: true,
                                showsDuration: true,
                                showsFavorite: true,
                                showsMenu: true,
                                playAction: {
                                    Task { await model.play(track: track, queue: detail.tracks) }
                                },
                                onOpenAlbum: { pushedAlbum = $0 },
                                onOpenArtist: { pushedArtist = $0 },
                                onError: { actionError = $0 })
                        }
                    } header: {
                        HStack {
                            Text(L10n.tracksSection)
                                .font(.title2.weight(.semibold))
                            Spacer()
                            Text(L10n.tracksCount(detail.tracks.count))
                                .font(.subheadline)
                                .foregroundStyle(.secondary)
                        }
                        .textCase(nil)
                    }
                }
            }
            .listStyle(.insetGrouped)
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
        }
    }

    /// Шапка UIX-7 (в List — Section с прозрачным фоном): обложка, название,
    /// исполнитель, год, баннеры и строка действий.
    @ViewBuilder
    private func header(width: CGFloat) -> some View {
        VStack(spacing: 0) {
            coverSection(width: width)

            VStack(spacing: 0) {
                Text(album.title)
                    .font(.title.bold())
                    .multilineTextAlignment(.center)
                    .padding(.horizontal, 16)
                    .padding(.top, 16)

                Button {
                    pushedArtist = artistForAlbum()
                } label: {
                    Text(album.artist)
                        .font(.body)
                        .foregroundStyle(.tint)
                        .frame(maxWidth: .infinity, minHeight: 44)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .padding(.top, 4)

                Text(String(album.year))
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .padding(.top, 2)
            }

            // Локальные баннеры UIX-13 (albumNotFound из меню ⋮ / ошибка загрузки).
            if let actionError {
                ErrorBanner(
                    message: actionError,
                    onClose: { self.actionError = nil })
                    .padding(.vertical, 8)
            }
            if let loadError = loadState.errorMessage, detail == nil {
                ErrorBanner(
                    message: loadError,
                    onRetry: { Task { await load() } })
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
                }
            }
        }
    }

    private var artworkID: String? {
        let hasCover = (detail?.coverUrl ?? album.coverUrl) != nil
        return hasCover ? String(album.id) : nil
    }

    private func artistForAlbum() -> Artist {
        model.artists.first { $0.name == album.artist }
            ?? Artist(id: 0, name: album.artist)
    }

    /// Обложка UIX-7: статичная (BUG-10), ширина окна − 32, квадрат, r8.
    /// BUG-10 follow-up 4: clipShape применяется к самому ArtworkView (обложке),
    /// а не к прозрачному Color.clear-контейнеру с overlay — поэтому скругляется
    /// именно видимая обложка и все четыре угла имеют один радиус; тени нет.
    private func coverSection(width: CGFloat) -> some View {
        let side = max(width - 32, 1)
        return ArtworkView(artworkID: artworkID, placeholderIcon: "opticaldisc")
            .frame(width: side, height: side)
            .clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
            .frame(maxWidth: .infinity)
    }

    /// Строка действий UIX-7: «Играть» (круг 56×56), «Перемешать», сердечко альбома.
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

    private func load() async {
        guard detail == nil else { return }
        loadState = .loading
        do {
            detail = try await model.client.album(id: album.id)
            loadState = .loaded
        } catch {
            loadState = .failed(L10n.message(for: error))
        }
    }
}
