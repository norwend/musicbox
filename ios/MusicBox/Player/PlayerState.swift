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
            RoundedRectangle(cornerRadius: 6)
                .fill(.quaternary)
                .frame(width: 36, height: 36)
                .overlay(Image(systemName: "music.note"))
            VStack(alignment: .leading, spacing: 2) {
                Text(player.currentTrack?.title ?? "Ничего не играет")
                    .font(.subheadline.weight(.medium))
                    .lineLimit(1)
                Text(player.currentTrack?.artist ?? "MusicBox")
                    .font(.caption2)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
            }
            Spacer()
            Image(systemName: player.isPlaying ? "pause.fill" : "play.fill")
                .font(.title3)
        }
        .padding(10)
        .glassEffect(.regular, in: .capsule)  // Liquid Glass (iOS 26+)
        .clipShape(.capsule)
        .shadow(color: .black.opacity(0.15), radius: 12, y: 4)
    }
}
