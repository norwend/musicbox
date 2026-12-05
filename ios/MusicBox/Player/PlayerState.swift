import AVFoundation
import MediaPlayer
import SwiftUI
import UIKit

/// Контейнер UIImage, безопасно пересекающий границу `MPMediaItemArtwork`
/// (requestHandler — `@Sendable`).
private final class SendableImage: @unchecked Sendable {
    let image: UIImage
    init(_ image: UIImage) { self.image = image }
}

/// Общее состояние плеера: AVPlayer, Now Playing (локскрин/remote), мини-бар.
/// Живёт в RootView (@State) и переживает закрытие PlayerView — воспроизведение
/// продолжается в фоне и под мини-баром.
@Observable
@MainActor
final class PlayerState {
    private(set) var currentTrack: Track?
    private(set) var isPlaying = false
    private(set) var currentTime: Double = 0
    private(set) var duration: Double = 0
    private(set) var artwork: UIImage?

    private var avPlayer: AVPlayer?
    private var timeObserver: Any?
    private var itemStatusObservation: NSKeyValueObservation?
    private var itemEndedObserver: NSObjectProtocol?
    private var interruptionObserver: NSObjectProtocol?
    private var routeChangeObserver: NSObjectProtocol?
    private var token: String = ""
    private var artworkID: String?
    private var client: CoreClient?
    private var artworkCacheDir: String?
    private var artworkForNowPlaying: SendableImage?

    init() {
        configureRemoteCommands()
        observeNotifications()
    }

    /// Запуск трека: аудио-сессия .playback, стрим с Bearer-заголовком,
    /// периодический observer → прогресс + Now Playing. Обложка и scrobble — через mbcore.
    func play(
        track: Track,
        streamUrl: URL,
        token: String,
        artworkID: String? = nil,
        client: CoreClient? = nil,
        artworkCacheDir: String? = nil
    ) {
        let session = AVAudioSession.sharedInstance()
        try? session.setCategory(.playback)
        try? session.setActive(true)

        stopCurrentPlayback()

        self.token = token
        self.artworkID = artworkID
        self.client = client
        self.artworkCacheDir = artworkCacheDir
        self.artwork = nil
        self.artworkForNowPlaying = nil

        // На iOS константа AVURLAssetHTTPHeaderFieldsKey не экспортируется в Swift —
        // ключ передаётся строкой (работает в AVFoundation на iOS 7+).
        let options: [String: Any] = [
            "AVURLAssetHTTPHeaderFieldsKey": ["Authorization": "Bearer \(token)"]
        ]
        let asset = AVURLAsset(url: streamUrl, options: options)
        let item = AVPlayerItem(asset: asset)
        item.preferredForwardBufferDuration = 15
        let player = AVPlayer(playerItem: item)
        player.automaticallyWaitsToMinimizeStalling = true

        avPlayer = player
        currentTrack = track
        currentTime = 0
        duration = 0

        observe(item: item)

        timeObserver = player.addPeriodicTimeObserver(
            forInterval: CMTime(seconds: 1, preferredTimescale: 600),
            queue: .main
        ) { [weak self] time in
            let seconds = time.seconds
            Task { @MainActor in
                self?.currentTime = seconds
                self?.updateNowPlayingInfo()
            }
        }

        player.play()
        isPlaying = true
        scrobble("play")
        loadArtwork()
        updateNowPlayingInfo()
    }

    func toggle() {
        isPlaying ? pause() : resume()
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

    func seek(to seconds: Double) {
        guard let avPlayer else { return }
        let upperBound = duration > 0 ? duration : max(seconds, 0)
        let clamped = max(0, min(seconds, upperBound))
        let time = CMTime(seconds: clamped, preferredTimescale: 600)
        avPlayer.seek(to: time)
        currentTime = clamped
        updateNowPlayingInfo()
    }

    private func stopCurrentPlayback() {
        if let avPlayer, let timeObserver {
            avPlayer.removeTimeObserver(timeObserver)
        }
        timeObserver = nil
        itemStatusObservation = nil
        if let itemEndedObserver {
            NotificationCenter.default.removeObserver(itemEndedObserver)
            itemEndedObserver = nil
        }
        avPlayer?.pause()
        avPlayer = nil
    }

    // MARK: Наблюдение за AVPlayerItem

    private func observe(item: AVPlayerItem) {
        itemStatusObservation = item.observe(\.status, options: [.new]) { [weak self] _, _ in
            Task { @MainActor in
                self?.handleCurrentItemStatus()
            }
        }
        itemEndedObserver = NotificationCenter.default.addObserver(
            forName: .AVPlayerItemDidPlayToEndTime,
            object: item,
            queue: .main
        ) { [weak self] _ in
            Task { @MainActor in
                self?.isPlaying = false
                self?.currentTime = 0
                self?.scrobble("complete")
                self?.updateNowPlayingInfo()
            }
        }
    }

    private func handleCurrentItemStatus() {
        guard let item = avPlayer?.currentItem else { return }
        switch item.status {
        case .readyToPlay:
            let seconds = item.duration.seconds
            if seconds.isFinite, seconds > 0 { duration = seconds }
        case .failed:
            isPlaying = false
        default:
            break
        }
    }

    // MARK: Аудио-сессия: прерывания и смена маршрута

    private func observeNotifications() {
        interruptionObserver = NotificationCenter.default.addObserver(
            forName: AVAudioSession.interruptionNotification,
            object: AVAudioSession.sharedInstance(),
            queue: .main
        ) { [weak self] note in
            Task { @MainActor in
                self?.handleInterruption(note)
            }
        }
        routeChangeObserver = NotificationCenter.default.addObserver(
            forName: AVAudioSession.routeChangeNotification,
            object: AVAudioSession.sharedInstance(),
            queue: .main
        ) { [weak self] note in
            Task { @MainActor in
                self?.handleRouteChange(note)
            }
        }
    }

    private func handleInterruption(_ note: Notification) {
        guard let info = note.userInfo,
              let rawType = info[AVAudioSessionInterruptionTypeKey] as? UInt,
              let type = AVAudioSession.InterruptionType(rawValue: rawType) else { return }
        switch type {
        case .began:
            pause()
        case .ended:
            if let rawOptions = info[AVAudioSessionInterruptionOptionKey] as? UInt,
               AVAudioSession.InterruptionOptions(rawValue: rawOptions).contains(.shouldResume) {
                resume()
            }
        @unknown default:
            break
        }
    }

    private func handleRouteChange(_ note: Notification) {
        guard let rawReason = note.userInfo?[AVAudioSessionRouteChangeReasonKey] as? UInt,
              AVAudioSession.RouteChangeReason(rawValue: rawReason) == .oldDeviceUnavailable else {
            return
        }
        pause()
    }

    // MARK: Now Playing (локскрин / Control Center)

    private func loadArtwork() {
        guard let artworkID, let client, let artworkCacheDir else { return }
        Task { @MainActor in
            guard let file = try? await client.artworkFetch(artworkID: artworkID, cacheDir: artworkCacheDir),
                  let image = UIImage(contentsOfFile: file.path) else { return }
            self.artwork = image
            self.artworkForNowPlaying = SendableImage(image)
            self.updateNowPlayingInfo()
        }
    }

    /// Скробблинг события воспроизведения через mbcore (U7).
    private func scrobble(_ event: String) {
        guard let track = currentTrack, let client else { return }
        let position = event == "complete" ? duration : currentTime
        Task { @MainActor in
            try? await client.scrobble(
                trackId: track.id,
                event: event,
                position: position,
                duration: duration)
        }
    }

    private func updateNowPlayingInfo() {
        guard let track = currentTrack else {
            MPNowPlayingInfoCenter.default().nowPlayingInfo = nil
            return
        }
        var info: [String: Any] = [
            MPMediaItemPropertyTitle: track.title,
            MPMediaItemPropertyArtist: track.artist,
            MPMediaItemPropertyAlbumTitle: track.album,
            MPNowPlayingInfoPropertyElapsedPlaybackTime: currentTime,
            MPNowPlayingInfoPropertyPlaybackRate: isPlaying ? 1.0 : 0.0,
        ]
        if duration > 0 {
            info[MPMediaItemPropertyPlaybackDuration] = duration
        }
        if let box = artworkForNowPlaying {
            info[MPMediaItemPropertyArtwork] = MPMediaItemArtwork(boundsSize: box.image.size) { _ in
                box.image
            }
        }
        MPNowPlayingInfoCenter.default().nowPlayingInfo = info
    }

    // MARK: Remote commands (наушники/локскрин/Динамический остров)

    private func configureRemoteCommands() {
        let commandCenter = MPRemoteCommandCenter.shared()
        commandCenter.playCommand.addTarget { [weak self] _ in
            Task { @MainActor in self?.resume() }
            return .success
        }
        commandCenter.pauseCommand.addTarget { [weak self] _ in
            Task { @MainActor in self?.pause() }
            return .success
        }
        commandCenter.togglePlayPauseCommand.addTarget { [weak self] _ in
            Task { @MainActor in self?.toggle() }
            return .success
        }
        commandCenter.changePlaybackPositionCommand.addTarget { [weak self] event in
            let position = (event as? MPChangePlaybackPositionCommandEvent)?.positionTime
            Task { @MainActor in
                if let position {
                    self?.seek(to: position)
                }
            }
            return .success
        }
        // Очередь — в mbcore (docs/client-core.md §1); команды next/previous
        // включаются, когда появится C-API очереди.
        commandCenter.nextTrackCommand.isEnabled = false
        commandCenter.previousTrackCommand.isEnabled = false
    }
}

/// Мини-плеер над таб-баром: обложка + прогресс + управление, системное стекло.
struct MiniPlayerView: View {
    @Environment(PlayerState.self) private var player
    let onTap: () -> Void

    var body: some View {
        Button(action: onTap) {
            HStack(spacing: 12) {
                Group {
                    if let artwork = player.artwork {
                        Image(uiImage: artwork)
                            .resizable()
                            .scaledToFill()
                    } else {
                        RoundedRectangle(cornerRadius: 6)
                            .fill(.quaternary)
                            .overlay(Image(systemName: "music.note").foregroundStyle(.secondary))
                    }
                }
                .frame(width: 36, height: 36)
                .clipShape(RoundedRectangle(cornerRadius: 6))

                VStack(alignment: .leading, spacing: 2) {
                    Text(player.currentTrack?.title ?? L10n.nothingPlaying)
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
            .overlay(alignment: .bottom) {
                ProgressView(value: player.currentTime, total: max(player.duration, 1))
                    .progressViewStyle(.linear)
                    .tint(.secondary)
                    .padding(.horizontal, 10)
                    .padding(.bottom, 2)
            }
            .glassEffect(.regular, in: .capsule)
            .clipShape(.capsule)
        }
        .buttonStyle(.plain)
        .accessibilityLabel(player.currentTrack?.title ?? L10n.nothingPlaying)
    }
}
