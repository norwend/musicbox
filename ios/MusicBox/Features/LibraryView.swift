import SwiftUI

struct LibraryView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        NavigationStack {
            List(model.albums) { album in
                NavigationLink(value: album) {
                    AlbumRow(
                        album: album,
                        coverURL: model.artworkURL(for: album.coverUrl),
                        token: model.token,
                        isFavorite: model.isFavorite(kind: "album", id: String(album.id)),
                        toggleFavorite: {
                            Task { await model.toggleFavorite(kind: "album", id: String(album.id)) }
                        })
                }
            }
            .navigationTitle("Библиотека")
            .navigationDestination(for: Album.self) { album in
                AlbumView(album: album)
            }
            .overlay {
                if model.isLoading && model.albums.isEmpty {
                    ProgressView()
                }
            }
            .overlay(alignment: .bottom) {
                if let errorMessage = model.errorMessage {
                    Text(errorMessage)
                        .font(.caption)
                        .padding(.horizontal, 12)
                        .padding(.vertical, 8)
                        .background(.red.opacity(0.12), in: Capsule())
                        .padding()
                }
            }
            .task { await model.loadAlbums() }
            .task { await model.loadFavorites() }
            .refreshable {
                await model.loadAlbums()
                await model.loadFavorites()
            }
        }
    }
}

private struct AlbumRow: View {
    let album: Album
    let coverURL: URL?
    let token: String
    let isFavorite: Bool
    let toggleFavorite: () -> Void

    var body: some View {
        HStack(spacing: 12) {
            RemoteArtwork(url: coverURL, token: token, size: 48, cornerRadius: 8)
            VStack(alignment: .leading, spacing: 2) {
                Text(album.title).font(.headline)
                Text("\(album.artist) · \(album.year)")
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            }
            Spacer()
            Button(action: toggleFavorite) {
                Image(systemName: isFavorite ? "heart.fill" : "heart")
                    .foregroundStyle(.tint)
            }
            .buttonStyle(.borderless)
        }
    }
}
