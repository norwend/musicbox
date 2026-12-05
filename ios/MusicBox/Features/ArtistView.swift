import SwiftUI

/// Экран артиста: герой + дискография (альбомы, отфильтрованные по имени).
/// mbcoreArtists/Artist готовы (docs/ios.md §3, фаза 1); детальный дискография —
/// по мере появления серверного эндпоинта артиста.
struct ArtistView: View {
    @Environment(AppModel.self) private var model
    let artist: Artist

    private var albums: [Album] {
        model.albums.filter { $0.artist == artist.name }
    }

    // TODO(artist-photo): подтягивать фото артиста (серверный эндпоинт) — отдельная задача.
    // TODO(artist-top-tracks): топ-треки артиста — позже, отдельная задача.

    /// Первые 4 альбома артиста для коллажа аватара (UIX-8).
    private var collageAlbums: [Album] {
        Array(albums.prefix(4))
    }

    /// Аватар UIX-8: 128×128, RoundedRectangle(24), внутри сетка 2×2 мини-обложек.
    private var avatar: some View {
        RoundedRectangle(cornerRadius: 24)
            .fill(.quaternary)
            .frame(width: 128, height: 128)
            .overlay {
                LazyVGrid(
                    columns: [
                        GridItem(.flexible(), spacing: 0),
                        GridItem(.flexible(), spacing: 0),
                    ],
                    spacing: 0
                ) {
                    ForEach(0..<4, id: \.self) { index in
                        collageCell(index: index)
                    }
                }
                .frame(width: 128, height: 128)
            }
            .clipShape(RoundedRectangle(cornerRadius: 24))
    }

    @ViewBuilder
    private func collageCell(index: Int) -> some View {
        if index < collageAlbums.count {
            ArtworkView(artworkID: model.artworkID(forAlbum: collageAlbums[index]))
                .aspectRatio(1, contentMode: .fill)
                .clipShape(RoundedRectangle(cornerRadius: 4))
        } else {
            Rectangle()
                .fill(.quaternary)
                .overlay {
                    Image(systemName: "music.mic")
                        .foregroundStyle(.secondary)
                }
                .aspectRatio(1, contentMode: .fill)
                .clipShape(RoundedRectangle(cornerRadius: 4))
        }
    }

    var body: some View {
        ScrollView {
            VStack(spacing: 20) {
                VStack(spacing: 12) {
                    avatar
                    Text(artist.name)
                        .font(.title2.bold())
                        .multilineTextAlignment(.center)
                }
                .frame(maxWidth: .infinity)
                .padding(.top, 16)

                if albums.isEmpty {
                    ContentUnavailableView(
                        L10n.noAlbums,
                        systemImage: "opticaldisc",
                        description: Text(L10n.noAlbumsDescription))
                } else {
                    VStack(alignment: .leading, spacing: 12) {
                        Text(L10n.albums)
                            .font(.title2.weight(.semibold))
                            .padding(.horizontal)
                        AlbumGrid(albums: albums)
                    }
                }
            }
            .padding(.bottom, 24)
        }
        .navigationTitle(artist.name)
        .navigationBarTitleDisplayMode(.inline)
        .task {
            if model.albums.isEmpty {
                await model.loadAlbums()
            }
        }
    }
}
