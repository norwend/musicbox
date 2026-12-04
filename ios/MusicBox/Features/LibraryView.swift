import SwiftUI

struct LibraryView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        NavigationStack {
            List(model.albums) { album in
                NavigationLink(value: album) {
                    AlbumRow(album: album, coverURL: model.artworkURL(for: album.coverUrl))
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
            .refreshable { await model.loadAlbums() }
        }
    }
}

private struct AlbumRow: View {
    let album: Album
    let coverURL: URL?

    var body: some View {
        HStack(spacing: 12) {
            AsyncImage(url: coverURL) { image in
                image.resizable().scaledToFill()
            } placeholder: {
                RoundedRectangle(cornerRadius: 8)
                    .fill(.quaternary)
                    .overlay {
                        Image(systemName: "opticaldisc")
                            .foregroundStyle(.secondary)
                    }
            }
            .frame(width: 48, height: 48)
            .clipShape(RoundedRectangle(cornerRadius: 8))
            VStack(alignment: .leading, spacing: 2) {
                Text(album.title).font(.headline)
                Text("\(album.artist) · \(album.year)")
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            }
        }
    }
}
