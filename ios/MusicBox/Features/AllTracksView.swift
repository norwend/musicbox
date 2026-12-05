import SwiftUI

/// Все треки сервера — отсюда отмечаем избранное.
struct AllTracksView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List(model.tracks) { track in
            HStack(spacing: 12) {
                NavigationLink {
                    PlayerView(track: track)
                } label: {
                    HStack(spacing: 12) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(track.title).font(.headline)
                            Text(track.artist)
                                .font(.subheadline)
                                .foregroundStyle(.secondary)
                        }
                        Spacer()
                        Text(timeString(track.duration))
                            .monospacedDigit()
                            .foregroundStyle(.secondary)
                    }
                }
                Button {
                    Task { await model.toggleFavorite(kind: "track", id: String(track.id)) }
                } label: {
                    Image(systemName: model.isFavorite(kind: "track", id: String(track.id)) ? "heart.fill" : "heart")
                        .foregroundStyle(.tint)
                }
                .buttonStyle(.borderless)
            }
        }
        .navigationTitle("Треки")
        .overlay {
            if model.tracks.isEmpty && !model.isLoading {
                ContentUnavailableView(
                    "Нет треков",
                    systemImage: "music.note.list",
                    description: Text("Загрузите музыку на сервер — она появится здесь."))
            }
        }
        .task {
            await model.loadTracks()
            await model.loadFavorites()
        }
        .refreshable {
            await model.loadTracks()
            await model.loadFavorites()
        }
    }

    private func timeString(_ seconds: Int) -> String {
        String(format: "%d:%02d", seconds / 60, seconds % 60)
    }
}
