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

    var body: some View {
        ScrollView {
            VStack(spacing: 20) {
                VStack(spacing: 12) {
                    Circle()
                        .fill(.quaternary)
                        .frame(width: 120, height: 120)
                        .overlay {
                            Image(systemName: "music.mic")
                                .font(.system(size: 40))
                                .foregroundStyle(.secondary)
                        }
                    Text(artist.name)
                        .font(.title2.bold())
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
                            .font(.headline)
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
