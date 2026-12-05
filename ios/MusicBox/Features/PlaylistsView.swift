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
            }
        }
        .navigationTitle("Плейлисты")
        .task { await model.loadPlaylists() }
        .refreshable { await model.loadPlaylists() }
    }
}
