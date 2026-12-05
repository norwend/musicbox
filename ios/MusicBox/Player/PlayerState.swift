import AVFoundation
import MediaPlayer
import SwiftUI

/// Общее состояние плеера: AVPlayer, Now Playing (локскрин/remote), мини-бар.
/// Живёт в RootView (@State) и переживает закрытие PlayerView — воспроизведение
/// продолжается в фоне и под мини-баром.
@Observable
@MainActor
final class PlayerState {
    private(set) var currentTrack: Track?
    private(set) var isPlaying = false
    private var avPlayer: AVPlayer?
    private var timeObserver: Any?

    init() {
        configureRemoteCommands()
    }

    /// Запуск трека: аудио-сессия .playback, стрим с Bearer-заголовком,
    /// буфер 15 с вперёд, периодический observer → Now Playing.
    func play(track: Track, streamUrl: URL, token: String) {
        let session = AVAudioSession.sharedInstance()
        try? session.setCategory(.playback)
        try? session.setActive(true)

        stopCurrentPlayback()

        // На iOS константа AVURLAssetHTTPHeaderFieldsKey не экспортируется в Swift —
        // ключ передаётся строкой (работает в AVFoundation на iOS 7+).
        let options: [String: Any] = [
            "AVURLAssetHTTPHeaderFieldsKey": ["Authorization": "Bearer \(token)"]
        ]
        let asset = AVURLAsset(url: streamUrl, options: options)
        let item = AVPlayerItem(asset: asset)
        item.preferredForwardBufferDuration = 15  // ~15 с впереди — сглаживает недобор сети
        let player = AVPlayer(playerItem: item)
        player.automaticallyWaitsToMinimizeStalling = true

        avPlayer = player
        currentTrack = track
        timeObserver = player.addPeriodicTimeObserver(
            forInterval: CMTime(seconds: 1, preferredTimescale: 600),
            queue: .main
        ) { [weak self] _ in
            Task { @MainActor in
                self?.updateNowPlayingInfo()
            }
        }

        player.play()
        isPlaying = true
        updateNowPlayingInfo()
    }

    func toggle() {
        if isPlaying {
            pause()
        } else {
            resume()
        }
    }

    func resume() {
        guard currentTrack != nil else { return }
        avPlayer?.play()
        isPlaying = true
        updateNowPlayingInfo()
    }

    func pause() {
        avPlayer?.pause()
        isPlaying = false
        updateNowPlayingInfo()
    }

    private func stopCurrentPlayback() {
        if let avPlayer, let timeObserver {
            avPlayer.removeTimeObserver(timeObserver)
        }
        timeObserver = nil
        avPlayer?.pause()
        avPlayer = nil
    }

    /// Локскрин / Control Center: title/artist, elapsed, duration, playbackRate.
    private func updateNowPlayingInfo() {
        guard let track = currentTrack else {
            MPNowPlayingInfoCenter.default().nowPlayingInfo = nil
            return
        }
        var info: [String: Any] = [
            MPMediaItemPropertyTitle: track.title,
            MPMediaItemPropertyArtist: track.artist,
            MPNowPlayingInfoPropertyElapsedPlaybackTime: avPlayer?.currentTime().seconds ?? 0,
            MPNowPlayingInfoPropertyPlaybackRate: isPlaying ? 1.0 : 0.0,
        ]
        // Duration известна не сразу: для remote-ассета asset.duration может быть indefinite.
        if let duration = avPlayer?.currentItem?.asset.duration.seconds,
           duration.isFinite, duration > 0 {
            info[MPMediaItemPropertyPlaybackDuration] = duration
        }
        MPNowPlayingInfoCenter.default().nowPlayingInfo = info
    }

    private func configureRemoteCommands() {
        let commandCenter = MPRemoteCommandCenter.shared()
        // Обработчики MPRemoteCommand приходят не на MainActor —
        // тело оборачиваем в Task { @MainActor } (Swift 6 strict concurrency).
        commandCenter.playCommand.addTarget { [weak self] _ in
            Task { @MainActor in
                self?.resume()
            }
            return .success
        }
        commandCenter.pauseCommand.addTarget { [weak self] _ in
            Task { @MainActor in
                self?.pause()
            }
            return .success
        }
        commandCenter.togglePlayPauseCommand.addTarget { [weak self] _ in
            Task { @MainActor in
                self?.toggle()
            }
            return .success
        }
        // Очередь ещё не подключена — переключение треков недоступно.
        commandCenter.nextTrackCommand.isEnabled = false
        commandCenter.previousTrackCommand.isEnabled = false
    }
}

/// Мини-плеер поверх вкладок: читает PlayerState, тап открывает полный плеер.
struct MiniPlayerView: View {
    @Environment(PlayerState.self) private var player
    let onTap: () -> Void

    var body: some View {
        Button(action: onTap) {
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
        .buttonStyle(.plain)
    }
}
