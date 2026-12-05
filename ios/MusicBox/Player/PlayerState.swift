import SwiftUI

/// Общее состояние плеера: очередь, текущий трек, seek/Now Playing.
/// TODO(фаза 4): сюда переедет AVPlayer из PlayerView, очередь из mbcore.
@Observable
@MainActor
final class PlayerState {
    var currentTrack: Track?
    var isPlaying = false
}

/// Мини-плеер поверх вкладок; пока статичная заглушка.
struct MiniPlayerView: View {
    @Environment(PlayerState.self) private var player

    var body: some View {
        HStack(spacing: 12) {
            Image(systemName: "music.note")
                .foregroundStyle(.secondary)
            Text(player.currentTrack?.title ?? "Ничего не играет")
                .font(.subheadline)
                .lineLimit(1)
            Spacer()
            Image(systemName: player.isPlaying ? "pause.fill" : "play.fill")
                .foregroundStyle(.secondary)
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 10)
        .background(.bar)
    }
}
