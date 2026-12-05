import SwiftUI

/// Экран «Плейлисты»: плейлисты с сервера (имя + число треков).
struct PlaylistsView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List(model.playlists) { playlist in
            HStack(spacing: 12) {
                Text(playlist.name).font(.headline)
                Spacer()
                Label("\(playlist.trackCount)", systemImage: "music.note")
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
                Button {
                    Task { await model.toggleFavorite(kind: "playlist", id: playlist.id) }
                } label: {
                    Image(systemName: model.isFavorite(kind: "playlist", id: playlist.id) ? "heart.fill" : "heart")
                        .foregroundStyle(.tint)
                }
                .buttonStyle(.borderless)
            }
        }
        .navigationTitle("Плейлисты")
        .task {
            await model.loadPlaylists()
            await model.loadFavorites()
        }
        .refreshable {
            await model.loadPlaylists()
            await model.loadFavorites()
        }
    }
}
