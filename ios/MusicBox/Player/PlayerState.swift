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

/// Строка синхронного текста (LRC): момент времени + текст.
struct SyncedLine: Identifiable, Hashable {
    let time: Double
    let text: String
    var id: Double { time }
}

/// Общее состояние плеера: AVPlayer, очередь mbcore (next/previous), Now Playing,
/// тексты. Живёт в RootView (@State) и переживает закрытие PlayerView.
@Observable
@MainActor
final class PlayerState {
    private(set) var currentTrack: Track?
    private(set) var isPlaying = false
    private(set) var currentTime: Double = 0
    private(set) var duration: Double = 0
    private(set) var artwork: UIImage?
    private(set) var upNext: [Track] = []
    private(set) var lyrics: Lyrics?
    private(set) var syncedLines: [SyncedLine] = []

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
    /// BUG-22: активная задача загрузки текстов — новый трек/вызов отменяет старую
    /// серию повторов (паузы 5/15/30/60 c).
    private var lyricsTask: Task<Void, Never>?

    /// Cover-aware провайдер artworkID для next/previous (BUG-5 C3): AppModel отдаёт
    /// идентификатор обложки трека (nil — обложки нет, запрос/404 не нужен).
    var artworkIDProvider: ((Track) -> String?)?

    /// Лог приложения (LOG-4): player-события; ставится AppModel при инициализации.
    var log: LogStore?

    init() {
        configureRemoteCommands()
        observeNotifications()
    }

    /// Запуск трека + наполнение очереди mbcore. `queue` — список начиная с
    /// текущего трека ([tapped, ...up-next]); mbcore делает tapped-трек текущим.
    /// `queueAlreadyPrepared` — очередь mbcore уже наполнена вызывающим (shuffle):
    /// не пере-наполняем её и не двигаем current, чтобы mbcore current/next/upNext
    /// совпадали с запущенным треком (t18 finding API3-2).
    func play(
        track: Track,
        streamUrl: URL,
        token: String,
        artworkID: String? = nil,
        client: CoreClient? = nil,
        artworkCacheDir: String? = nil,
        queue: [Track] = [],
        queueAlreadyPrepared: Bool = false
    ) async {
        self.token = token
        self.client = client
        self.artworkCacheDir = artworkCacheDir
        self.upNext = Array(queue.dropFirst())

        if !queueAlreadyPrepared, let client, !queue.isEmpty {
            // Обычный запуск: сбрасываем shuffle, иначе queueSetTracks пересоберёт
            // порядок и mbcore current разойдётся с запущенным треком (инвариант B-3).
            _ = try? await client.queueSetShuffle(on: false)
            _ = try? await client.queueSetTracks(queue)
            _ = try? await client.queueNext()  // текущим становится queue[0]
        }

        beginPlayback(track: track, streamUrl: streamUrl, artworkID: artworkID)
    }

    /// AUTH-followup (AUTH-7): после смены пароля обновить client/token для будущих
    /// стримов, next/previous, текстов и скробблов. Текущее воспроизведение не
    /// останавливаем.
    func updateAuth(client: CoreClient, token: String) {
        self.client = client
        self.token = token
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

    /// Остановить воспроизведение и убрать мини-плеер (UIX-2, кнопка ✕).
    /// Код соответствует `PlayerState.stop()` из `specs/bugs.md` §BUG-3-2.
    func stop() {
        stopCurrentPlayback()
        currentTrack = nil
        isPlaying = false
        currentTime = 0
        duration = 0
        upNext = []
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

    func nextTrack() {
        Task { @MainActor in await self.advanceNext() }
    }

    func previousTrack() {
        Task { @MainActor in await self.advancePrevious() }
    }

    /// Текущая строка синхронного текста по позиции воспроизведения.
    func currentSyncedLine() -> SyncedLine? {
        syncedLines.last(where: { $0.time <= currentTime + 0.05 })
    }

    // MARK: Воспроизведение

    private func beginPlayback(track: Track, streamUrl: URL, artworkID: String?) {
        let session = AVAudioSession.sharedInstance()
        try? session.setCategory(.playback)
        try? session.setActive(true)

        stopCurrentPlayback()

        self.artworkID = artworkID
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
                // Недоступный/битый источник даёт невалидный CMTime → NaN/∞.
                // NaN утекает в PlayerView (Int(displayedTime)) и Now Playing,
                // где Int(Double.nan) — это trap (второй краш того же сценария).
                guard seconds.isFinite else { return }
                self?.currentTime = max(0, seconds)
                self?.updateNowPlayingInfo()
            }
        }

        player.play()
        isPlaying = true
        scrobble("play")
        loadArtwork()
        loadLyrics(for: track)
        updateNowPlayingInfo()
    }

    private func advanceNext() async {
        guard let client else { return }
        guard let next = try? await client.queueNext() else { return }
        guard let url = try? await client.streamUrl(trackId: next.id) else { return }
        if !upNext.isEmpty { upNext.removeFirst() }
        beginPlayback(track: next, streamUrl: url, artworkID: artworkIDProvider?(next))
    }

    private func advancePrevious() async {
        guard let client else { return }
        guard let previous = try? await client.queuePrevious() else { return }
        guard let url = try? await client.streamUrl(trackId: previous.id) else { return }
        if let current = currentTrack { upNext.insert(current, at: 0) }
        beginPlayback(track: previous, streamUrl: url, artworkID: artworkIDProvider?(previous))
    }

    private func stopCurrentPlayback() {
        if let avPlayer, let timeObserver {
            avPlayer.removeTimeObserver(timeObserver)
        }
        timeObserver = nil
        itemStatusObservation = nil
        if let itemEndedObserver {
            NotificationCenter.default.removeObserver(itemEndedObserver)
            self.itemEndedObserver = nil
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
                guard let self else { return }
                self.isPlaying = false
                self.scrobble("complete")
                await self.advanceNext()
                if !self.isPlaying {
                    // BUG-8 follow-up: следующего трека нет (конец очереди) —
                    // очищаем currentTrack/upNext, иначе аксессуар мини-плеера
                    // остаётся висеть, когда ничего не играет.
                    self.stop()
                }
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
            log?.append(
                "player",
                "AVPlayerItem failed \(item.error?.localizedDescription ?? "?")")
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
            let rawType = note.userInfo?[AVAudioSessionInterruptionTypeKey] as? UInt
            let rawOptions = note.userInfo?[AVAudioSessionInterruptionOptionKey] as? UInt
            Task { @MainActor in
                self?.handleInterruption(rawType: rawType, rawOptions: rawOptions)
            }
        }
        routeChangeObserver = NotificationCenter.default.addObserver(
            forName: AVAudioSession.routeChangeNotification,
            object: AVAudioSession.sharedInstance(),
            queue: .main
        ) { [weak self] note in
            let rawReason = note.userInfo?[AVAudioSessionRouteChangeReasonKey] as? UInt
            Task { @MainActor in
                self?.handleRouteChange(rawReason: rawReason)
            }
        }
    }

    private func handleInterruption(rawType: UInt?, rawOptions: UInt?) {
        guard let rawType, let type = AVAudioSession.InterruptionType(rawValue: rawType) else { return }
        switch type {
        case .began:
            pause()
        case .ended:
            if let rawOptions, AVAudioSession.InterruptionOptions(rawValue: rawOptions).contains(.shouldResume) {
                resume()
            }
        @unknown default:
            break
        }
    }

    private func handleRouteChange(rawReason: UInt?) {
        guard let rawReason, AVAudioSession.RouteChangeReason(rawValue: rawReason) == .oldDeviceUnavailable else {
            return
        }
        pause()
    }

    // MARK: Now Playing (локскрин / Control Center)

    private func loadArtwork() {
        // ASYNC-2: обложка Now Playing — через единственный конкурентный client.
        guard let artworkID, let client, let artworkCacheDir else { return }
        Task { @MainActor in
            let file: ArtworkFile
            do {
                file = try await client.artworkFetch(artworkID: artworkID, cacheDir: artworkCacheDir)
            } catch {
                print("[artwork] fetch failed for artworkID=\(artworkID): \(error)")
                return
            }
            guard let image = UIImage(contentsOfFile: file.path) else {
                print("[artwork] failed to decode \(file.path) (artworkID=\(artworkID))")
                return
            }
            self.artwork = image
            self.artworkForNowPlaying = SendableImage(image)
            self.updateNowPlayingInfo()
        }
    }

    /// Тексты: BUG-22 — при ошибке до 4 повторов с паузами 5/15/30/60 c (1+4
    /// попытки), отмена при смене трека/новом вызове. ASYNC-2: через единственный
    /// конкурентный client, каждая попытка не блокирует UI.
    private func loadLyrics(for track: Track) {
        self.lyrics = nil
        self.syncedLines = []
        lyricsTask?.cancel()
        guard let client else { return }
        lyricsTask = Task { @MainActor [weak self] in
            let delays: [Int] = [5, 15, 30, 60]  // паузы после неудачных попыток (BUG-22)
            for attempt in 1...(delays.count + 1) {
                if Task.isCancelled { return }
                do {
                    let lyrics = try await client.lyrics(trackId: track.id)
                    if Task.isCancelled { return }
                    self?.lyrics = lyrics
                    self?.syncedLines = Self.parseLRC(lyrics.synced ?? "")
                    return
                } catch {
                    if Task.isCancelled { return }
                    if attempt > delays.count { break }  // все повторы исчерпаны
                    let seconds = delays[attempt - 1]
                    self?.log?.append(
                        "net", "lyrics → retry in \(seconds)s (attempt \(attempt)/4)")
                    do {
                        try await Task.sleep(for: .seconds(seconds))
                    } catch {
                        return  // отменено новым треком/вызовом
                    }
                }
            }
        }
    }

    private static func parseLRC(_ lrc: String) -> [SyncedLine] {
        var result: [SyncedLine] = []
        for rawLine in lrc.components(separatedBy: .newlines) {
            let line = rawLine.trimmingCharacters(in: .whitespaces)
            guard line.hasPrefix("["), let close = line.firstIndex(of: "]") else { continue }
            let tag = line[line.index(after: line.startIndex)..<close]
            let text = line[line.index(after: close)...].trimmingCharacters(in: .whitespaces)
            let parts = tag.split(separator: ":")
            guard parts.count >= 2,
                  let minutes = Double(parts[0]),
                  let seconds = Double(parts[1]) else { continue }
            var time = minutes * 60 + seconds
            if parts.count >= 3, let fraction = Double(parts[2]) {
                time += fraction >= 100 ? fraction / 1000 : fraction / 100
            }
            result.append(SyncedLine(time: time, text: text))
        }
        return result.sorted { $0.time < $1.time }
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

    /// Обработчик обложки Now Playing. Обязан быть nonisolated: MediaPlayer вызывает
    /// его на своей внутренней очереди (*/accessQueue, jpegDataWithSize:), а замыкание,
    /// созданное внутри @MainActor-метода, наследует изоляцию MainActor и даёт
    /// Swift-runtime assertion → крэш (см. docs/specs/bugs.md BUG-6,
    /// крэш-лог LiveContainer-2026-12-05-231145.ips).
    nonisolated private static func nowPlayingArtworkHandler(
        _ box: SendableImage
    ) -> @Sendable (CGSize) -> UIImage {
        { _ in box.image }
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
            info[MPMediaItemPropertyArtwork] = MPMediaItemArtwork(
                boundsSize: box.image.size,
                requestHandler: Self.nowPlayingArtworkHandler(box))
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
        commandCenter.nextTrackCommand.addTarget { [weak self] _ in
            Task { @MainActor in self?.nextTrack() }
            return .success
        }
        commandCenter.previousTrackCommand.addTarget { [weak self] _ in
            Task { @MainActor in self?.previousTrack() }
            return .success
        }
    }
}

/// Мини-плеер над таб-баром (UIX-2): ✕, обложка 36×36, название/исполнитель,
/// Spacer, play/pause; системное стекло-капсула.
///
/// Капсула — НЕ внешняя `Button` (вложенные кнопки запрещены): тап по ней
/// открывает полный плеер через `onTapGesture`, а ✕ и play/pause — отдельные
/// `Button(.plain)` в HStack, которые перехватывают собственные тапы.
struct MiniPlayerView: View {
    @Environment(PlayerState.self) private var player
    let onTap: () -> Void
    /// true — контент системного аксессуара таб-бара: фон/капсулу рисует система,
    /// собственное стекло не накладываем (BUG-8 follow-up: двойной слой).
    var inAccessory: Bool = false

    var body: some View {
        if inAccessory {
            content
        } else {
            content
                .glassEffect(.regular, in: .capsule)
                .clipShape(.capsule)
        }
    }

    private var content: some View {
        HStack(alignment: .center, spacing: 12) {
            // BUG-8 follow-up: X и мини-обложка — более тесная пара (6 pt),
            // остальные зазоры строки остаются 12.
            HStack(spacing: 6) {
                Button {
                    player.stop()
                } label: {
                    Image(systemName: "xmark")
                        .font(.subheadline)
                        .foregroundStyle(.secondary)
                        .frame(width: 44, height: 44)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel(L10n.close)

                artwork
            }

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

            Button {
                player.toggle()
            } label: {
                Image(systemName: player.isPlaying ? "pause.fill" : "play.fill")
                    .font(.title3)
                    .frame(width: 44, height: 44)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(player.isPlaying ? L10n.pause : L10n.play)
        }
        .padding(10)
        .contentShape(.capsule)
        .onTapGesture { onTap() }
        .accessibilityLabel(player.currentTrack?.title ?? L10n.nothingPlaying)
    }

    private var artwork: some View {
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
    }
}
