import SwiftUI
import UIKit

@main
struct MusicBoxApp: App {
    @State private var model = AppModel()

    var body: some Scene {
        WindowGroup {
            RootView()
                .environment(model)
        }
    }
}

/// Тема оформления приложения (UIX-11): `system` — следовать системной.
enum AppearanceMode: String, CaseIterable, Identifiable, Hashable, Sendable {
    case system
    case light
    case dark

    var id: String { rawValue }

    /// nil — системная тема (`preferredColorScheme(nil)`).
    var colorScheme: ColorScheme? {
        switch self {
        case .system: return nil
        case .light: return .light
        case .dark: return .dark
        }
    }

    /// Заголовок для Picker «Оформление».
    var title: String {
        switch self {
        case .system: return L10n.appearanceAuto
        case .light: return L10n.appearanceLight
        case .dark: return L10n.appearanceDark
        }
    }
}

/// Модель приложения: сервер, токен, коллекции и per-resource состояние загрузки.
/// Бизнес-логика — в mbcore (C-API); здесь — только состояние и биндинги для SwiftUI.
@Observable
@MainActor
final class AppModel {
    private enum Keys {
        static let baseURL = "serverBaseURL"
        static let token = "serverToken"
        static let setupDone = "serverSetupDone"
        static let appearanceMode = "appearanceMode"
    }

    private(set) var client: CoreClient

    /// BUG-20: второй actor (свой CoreClient) для НЕобязательных вызовов —
    /// обложки, тексты, рекомендации, скробблинг. Зависший необязательный вызов
    /// больше не блокирует навигацию основного клиента. Заменяется вместе с `client`.
    private(set) var secondaryClient: CoreClient

    /// Кольцевой буфер логов приложения (LOG-3): один экземпляр на приложение.
    let log: LogStore

    // MARK: Воспроизведение (живёт в модели — BUG-3; переживает закрытие PlayerView и смену вкладок)
    private(set) var player = PlayerState()
    private(set) var playbackError: String?

    // MARK: Тост (UIX-10-4)
    private(set) var toast: String?
    private var toastTask: Task<Void, Never>?

    var baseURL: String {
        didSet { UserDefaults.standard.set(baseURL, forKey: Keys.baseURL) }
    }
    private(set) var token: String

    var isSetupDone: Bool {
        didSet { UserDefaults.standard.set(isSetupDone, forKey: Keys.setupDone) }
    }

    /// Тема оформления (UIX-11-1): хранится в UserDefaults «appearanceMode» (дефолт system).
    var appearance: AppearanceMode {
        didSet { UserDefaults.standard.set(appearance.rawValue, forKey: Keys.appearanceMode) }
    }

    // MARK: Данные
    private(set) var albums: [Album] = []
    private(set) var artists: [Artist] = []
    private(set) var tracks: [Track] = []
    private(set) var playlists: [Playlist] = []
    private(set) var providers: [Provider] = []
    private(set) var favTracks: [Track] = []
    private(set) var favAlbums: [Album] = []
    private(set) var favPlaylists: [Playlist] = []
    private(set) var recentPlays: [RecentPlay] = []
    private(set) var recommendations: [RecommendationCard] = []
    private(set) var profile: Profile?
    private(set) var searchResults: [Track] = []
    private(set) var packs: [Pack] = []
    private(set) var quotas: [Quota] = []

    // MARK: Состояния загрузки (per-resource)
    private(set) var albumsState: LoadState = .idle
    private(set) var artistsState: LoadState = .idle
    private(set) var tracksState: LoadState = .idle
    private(set) var playlistsState: LoadState = .idle
    private(set) var providersState: LoadState = .idle
    private(set) var favoritesState: LoadState = .idle
    /// Ошибка обновления избранного (toggle): показывается баннером, не полноэкранной
    /// ошибкой и не прячет контент (BUG-4).
    private(set) var favoriteError: String?
    /// Ошибка операций с плейлистами (создание/добавление трека) — UIX-9-4/UIX-10-3.
    private(set) var playlistError: String?
    /// Детали плейлиста с треками (UIX-9-3, API-1).
    private(set) var playlistDetail: PlaylistDetail?
    private(set) var playlistDetailState: LoadState = .idle
    private(set) var recentPlaysState: LoadState = .idle
    private(set) var recommendationsState: LoadState = .idle
    private(set) var profileState: LoadState = .idle
    private(set) var searchState: LoadState = .idle
    private(set) var packsState: LoadState = .idle
    private(set) var quotasState: LoadState = .idle

    init() {
        let url = UserDefaults.standard.string(forKey: Keys.baseURL) ?? "http://127.0.0.1:18080"
        let storedToken = KeychainStore.read(Keys.token) ?? "musicbox-dev"
        let logStore = LogStore()
        self.log = logStore
        self.baseURL = url
        self.token = storedToken
        self.client = CoreClient(baseURL: url, token: storedToken, log: logStore)
        self.secondaryClient = CoreClient(baseURL: url, token: storedToken, log: logStore)
        self.isSetupDone = UserDefaults.standard.bool(forKey: Keys.setupDone)
        self.appearance = AppearanceMode(
            rawValue: UserDefaults.standard.string(forKey: Keys.appearanceMode) ?? ""
        ) ?? .system
        // Cover-aware artworkID для next/previous (BUG-5 C3): nil для альбома без обложки.
        player.artworkIDProvider = { [weak self] track in
            self?.artworkID(forTrack: track)
        }
        player.log = log
        // BUG-20: плеер берёт второй клиент для текстов/скробблинга/обложки Now Playing.
        player.secondaryClient = secondaryClient
    }

    /// Проверка и переподключение к серверу. Вся проверка — в модели (не во View).
    @discardableResult
    func connect(baseURL: String, token: String) async -> Bool {
        log.append("app", "connect → \(baseURL)")
        let probe = CoreClient(baseURL: baseURL, token: token, log: log)
        do {
            _ = try await probe.albums(sort: "title")
        } catch {
            return false
        }
        self.baseURL = baseURL
        self.token = token
        KeychainStore.save(token, for: Keys.token)
        self.client = CoreClient(baseURL: baseURL, token: token, log: log)
        self.secondaryClient = CoreClient(baseURL: baseURL, token: token, log: log)
        player.secondaryClient = secondaryClient
        isSetupDone = true
        resetAllData()
        return true
    }

    /// Пересоздание CoreClient на сохранённых baseURL/token (дешёвый новый actor).
    /// Вызывается при транспортных сбоях вместо ручного «Подключение к серверу».
    func reconnect() {
        log.append("app", "reconnect (transport failure)")
        log.append("app", "reconnect → start")
        self.client = CoreClient(baseURL: baseURL, token: token, log: log)
        // BUG-20: второй клиент заменяется вместе с основным — у него свой actor.
        self.secondaryClient = CoreClient(baseURL: baseURL, token: token, log: log)
        player.secondaryClient = secondaryClient
    }

    /// BUG-9: транспортный сбой mbcore (MBCORE_ERR_TRANSPORT) — очередь actor'а
    /// могла «умереть», помогает только новый CoreClient.
    private func isTransportError(_ error: Error) -> Bool {
        (error as? MBCoreError)?.code == MBCORE_ERR_TRANSPORT
    }

    /// BUG-9: GET-запрос с одним reconnect() и одним повтором при транспортной
    /// ошибке (итого максимум 2 попытки); повторная ошибка — наружу в `.failed`.
    private func retryOnTransport<T>(
        _ request: @MainActor () async throws -> T
    ) async throws -> T {
        do {
            return try await request()
        } catch {
            guard isTransportError(error) else { throw error }
            reconnect()
            return try await request()
        }
    }

    /// Каталог дискового кэша обложек mbcore.
    var artworkCacheDir: String {
        let base = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first
            ?? FileManager.default.temporaryDirectory
        return base.appendingPathComponent("artwork", isDirectory: true).path
    }

    /// Идентификатор обложки альбома (nil — обложки нет, запрос не делаем).
    func artworkID(forAlbum album: Album) -> String? {
        album.coverUrl != nil ? String(album.id) : nil
    }

    /// Идентификатор обложки для трека (tracks отдают `cover_url: null` — смотрим альбом).
    func artworkID(forTrack track: Track) -> String? {
        guard let album = albums.first(where: { $0.id == track.albumId }) else { return nil }
        return artworkID(forAlbum: album)
    }

    /// Фетч обложки через mbcore (сеть + дисковый кэш — в mbcore, U4).
    /// BUG-20: необязательный вызов идёт через второй клиент, чтобы не блокировать навигацию.
    func artworkFile(forArtworkID id: String) async throws -> ArtworkFile {
        try await secondaryClient.artworkFetch(artworkID: id, cacheDir: artworkCacheDir)
    }

    // MARK: Загрузка коллекций

    func loadAlbums() async {
        albumsState = .loading
        do {
            albums = try await retryOnTransport { try await client.albums(sort: "title") }
            albumsState = .loaded
        } catch {
            let message = L10n.message(for: error)
            albumsState = .failed(message)
            log.append("app", "loadAlbums → err \(message)")
        }
    }

    func loadArtists() async {
        artistsState = .loading
        do {
            artists = try await retryOnTransport { try await client.artists() }
            artistsState = .loaded
        } catch {
            let message = L10n.message(for: error)
            artistsState = .failed(message)
            log.append("app", "loadArtists → err \(message)")
        }
    }

    func loadTracks() async {
        tracksState = .loading
        do {
            tracks = try await retryOnTransport { try await client.tracks() }
            tracksState = .loaded
        } catch {
            let message = L10n.message(for: error)
            tracksState = .failed(message)
            log.append("app", "loadTracks → err \(message)")
        }
    }

    func loadPlaylists() async {
        playlistsState = .loading
        do {
            playlists = try await retryOnTransport { try await client.playlists() }
            playlistsState = .loaded
        } catch {
            let message = L10n.message(for: error)
            playlistsState = .failed(message)
            log.append("app", "loadPlaylists → err \(message)")
        }
    }

    func loadProviders() async {
        providersState = .loading
        do {
            providers = try await retryOnTransport { try await client.providers() }
            providersState = .loaded
        } catch {
            let message = L10n.message(for: error)
            providersState = .failed(message)
            log.append("app", "loadProviders → err \(message)")
        }
    }

    func loadFavorites() async {
        favoritesState = .loading
        do {
            try await retryOnTransport { try await refreshFavoritesMirror() }
        } catch {
            let message = L10n.message(for: error)
            favoritesState = .failed(message)
            log.append("app", "loadFavorites → err \(message)")
        }
    }

    /// Синхронизация @Observable-биндинга с кэшем избранного mbcore.
    /// Успешная синхронизация (toggle или loadFavorites) снимает баннер ошибки избранного.
    private func refreshFavoritesMirror() async throws {
        let favorites = try await client.favoritesCached()
        favTracks = favorites.tracks
        favAlbums = favorites.albums
        favPlaylists = favorites.playlists
        favoritesState = .loaded
        favoriteError = nil
    }

    func loadRecentPlays() async {
        recentPlaysState = .loading
        do {
            // BUG-20: необязательный вызов — через второй клиент.
            recentPlays = try await retryOnTransport {
                try await secondaryClient.playsRecent(limit: 20)
            }
            recentPlaysState = .loaded
        } catch {
            let message = L10n.message(for: error)
            recentPlaysState = .failed(message)
            log.append("app", "loadRecentPlays → err \(message)")
        }
    }

    func loadProfile() async {
        profileState = .loading
        do {
            profile = try await retryOnTransport { try await client.profile() }
            profileState = .loaded
        } catch {
            let message = L10n.message(for: error)
            profileState = .failed(message)
            log.append("app", "loadProfile → err \(message)")
        }
    }

    func loadPacks() async {
        packsState = .loading
        do {
            packs = try await retryOnTransport { try await client.packs() }
            packsState = .loaded
        } catch {
            let message = L10n.message(for: error)
            packsState = .failed(message)
            log.append("app", "loadPacks → err \(message)")
        }
    }

    func loadQuotas() async {
        quotasState = .loading
        do {
            quotas = try await retryOnTransport { try await client.quotas() }
            quotasState = .loaded
        } catch {
            let message = L10n.message(for: error)
            quotasState = .failed(message)
            log.append("app", "loadQuotas → err \(message)")
        }
    }

    func search(_ query: String) async {
        let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else {
            searchResults = []
            searchState = .idle
            return
        }
        searchState = .loading
        do {
            searchResults = try await client.search(trimmed)
            searchState = .loaded
        } catch {
            searchResults = []
            searchState = .failed(L10n.message(for: error))
        }
    }

    /// Рекомендации для библиотеки — seed выбирает mbcore (U3).
    /// BUG-20: необязательный вызов — через второй клиент.
    func loadRecommendations() async {
        recommendationsState = .loading
        do {
            recommendations = try await retryOnTransport {
                try await secondaryClient.recommendationsForLibrary(limit: 5)
            }
            recommendationsState = .loaded
        } catch {
            let message = L10n.message(for: error)
            recommendationsState = .failed(message)
            log.append("app", "loadRecommendations → err \(message)")
        }
    }

    // MARK: Воспроизведение

    /// Запуск трека из списка: играет мини-плеер, полный плеер не открывается (BUG-3).
    func play(track: Track, queue: [Track] = []) async {
        do {
            let url = try await client.streamUrl(trackId: track.id)
            let playQueue = queue.isEmpty ? [track] : Array(queue.drop(while: { $0.id != track.id }))
            let finalQueue = playQueue.isEmpty ? [track] : playQueue
            await player.play(
                track: track,
                streamUrl: url,
                token: token,
                artworkID: artworkID(forTrack: track),
                client: client,
                artworkCacheDir: artworkCacheDir,
                queue: finalQueue)
        } catch {
            log.append("app", "play → err \(L10n.message(for: error))")
            log.append("player", "streamUrl failed \(error)")
            playbackError = L10n.message(for: error)
        }
    }

    /// Перемешать (ui-spec §18, API-3, вариант B): перемешивание в mbcore —
    /// queueSetTracks(tracks) → mbcoreQueueSetShuffle(on:1) → queueNext (first) →
    /// mbcoreQueueUpcoming (upcoming) → player.play(track: first, queue: [first]+upcoming,
    /// queueAlreadyPrepared: true); Swift порядок не собирает.
    func playShuffle(_ tracks: [Track]) async {
        do {
            _ = try await client.queueSetTracks(tracks)
            try await client.queueSetShuffle(on: true)
            guard let first = try await client.queueNext() else { return }
            let upcoming = try await client.queueUpcoming()
            let url = try await client.streamUrl(trackId: first.id)
            await player.play(
                track: first,
                streamUrl: url,
                token: token,
                artworkID: artworkID(forTrack: first),
                client: client,
                artworkCacheDir: artworkCacheDir,
                queue: [first] + upcoming,
                queueAlreadyPrepared: true)
        } catch {
            playbackError = L10n.message(for: error)
        }
    }

    /// «Играть далее» (ui-spec §18, API-2): вставить трек следующим в очередь mbcore —
    /// mbcoreQueueInsertNext(track_json) → {"count":N} (сериализация Track — в
    /// CoreClient.queueInsertNext, как queueSetTracks). Результат — для тоста UIX-10-4.
    @discardableResult
    func playNext(track: Track) async -> Bool {
        do {
            _ = try await client.queueInsertNext(track)
            return true
        } catch {
            playbackError = L10n.message(for: error)
            return false
        }
    }

    /// Закрыть баннер ошибки воспроизведения (UIX-13).
    func clearPlaybackError() {
        playbackError = nil
    }

    // MARK: Тост (UIX-10-4)

    /// Показать тост: текст + VoiceOver-анонс, автоскрытие через 2 с.
    func showToast(_ message: String) {
        toast = message
        UIAccessibility.post(notification: .announcement, argument: message)
        toastTask?.cancel()
        toastTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(2))
            guard !Task.isCancelled else { return }
            self?.toast = nil
        }
    }

    /// Скрыть тост немедленно.
    func clearToast() {
        toastTask?.cancel()
        toastTask = nil
        toast = nil
    }

    // MARK: Плейлисты (UIX-9-4 / UIX-10-3)

    /// Создать плейлист (API-4): созданный Playlist или nil (текст ошибки — playlistError).
    func playlistCreate(name: String, description: String) async -> Playlist? {
        do {
            let playlist = try await client.playlistCreate(name: name, description: description)
            playlistError = nil
            await loadPlaylists()
            return playlist
        } catch {
            if isTransportError(error) { reconnect() }
            playlistError = L10n.message(for: error)
            return nil
        }
    }

    /// Сбросить текст ошибки операций с плейлистами (UIX-9-4/UIX-10-3).
    func clearPlaylistError() {
        playlistError = nil
    }

    /// Добавить трек в плейлист (API-5); успех — для тоста UIX-10-4.
    func playlistAddTrack(playlistID: String, trackID: String) async -> Bool {
        do {
            try await client.playlistAddTrack(playlistID: playlistID, trackID: trackID)
            playlistError = nil
            await loadPlaylists()
            return true
        } catch {
            if isTransportError(error) { reconnect() }
            playlistError = L10n.message(for: error)
            return false
        }
    }

    /// Детали плейлиста с треками (API-1) — источник данных PlaylistDetailView.
    func loadPlaylist(id: String) async -> PlaylistDetail? {
        playlistDetailState = .loading
        do {
            let detail = try await retryOnTransport { try await client.playlistDetail(id: id) }
            playlistDetail = detail
            playlistDetailState = .loaded
            return detail
        } catch {
            let message = L10n.message(for: error)
            playlistDetailState = .failed(message)
            log.append("app", "loadPlaylist → err \(message)")
            return nil
        }
    }

    /// Перегрузка для числового id (серверные идентификаторы — строки).
    func loadPlaylist(id: Int64) async -> PlaylistDetail? {
        await loadPlaylist(id: String(id))
    }

    /// Удалить трек из плейлиста (API-5) и обновить список/счётчики (UIX-9-3).
    func playlistRemoveTrack(playlistId: String, trackId: Int64) async -> Bool {
        do {
            try await client.playlistRemoveTrack(playlistID: playlistId, trackID: String(trackId))
            playlistError = nil
            await loadPlaylists()
            if playlistDetail?.id == playlistId {
                playlistDetail = try? await client.playlistDetail(id: playlistId)
            }
            return true
        } catch {
            if isTransportError(error) { reconnect() }
            playlistError = L10n.message(for: error)
            return false
        }
    }

    func saveProfile(displayName: String) async -> Bool {
        do {
            try await client.profileSet(displayName: displayName)
            profile?.displayName = displayName
            return true
        } catch {
            if isTransportError(error) { reconnect() }
            return false
        }
    }

    func setProviderEnabled(id: String, enabled: Bool) async -> Bool {
        do {
            try await client.setProviderEnabled(id: id, enabled: enabled)
            if let index = providers.firstIndex(where: { $0.id == id }) {
                providers[index].enabled = enabled
            }
            return true
        } catch {
            if isTransportError(error) { reconnect() }
            return false
        }
    }

    // MARK: Избранное

    func isFavorite(kind: String, id: String) -> Bool {
        // Зеркало кэша mbcore для синхронного рендера; источник истины — mbcoreIsFavorite.
        switch kind {
        case "album":
            return favAlbums.contains { String($0.id) == id }
        case "playlist":
            return favPlaylists.contains { $0.id == id }
        default:
            return favTracks.contains { String($0.id) == id }
        }
    }

    /// Переключение избранного: оптимистичный toggle + откат и ресинк — в mbcore (U2),
    /// Swift лишь перечитывает @Observable-зеркало. Ошибка не переводит список в
    /// полноэкранное `.failed` — только баннер `favoriteError` (BUG-4).
    func toggleFavorite(kind: String, id: String) async {
        do {
            let on = !isFavorite(kind: kind, id: id)
            try await client.favoriteToggle(kind: kind, id: id, on: on)
            try await refreshFavoritesMirror()
        } catch {
            // BUG-9: POST не ретраится — только reconnect() без повтора (BUG-9-C).
            if isTransportError(error) { reconnect() }
            log.append("app", "toggleFavorite → err \(L10n.message(for: error))")
            favoriteError = L10n.message(for: error)
        }
    }

    /// Закрыть баннер ошибки обновления избранного (UIX-13).
    func clearFavoriteError() {
        favoriteError = nil
    }

    // MARK: Импорт

    func upload(filename: String, data: Data) async -> UploadJob? {
        do {
            return try await client.upload(filename: filename, data: data)
        } catch {
            if isTransportError(error) { reconnect() }
            return nil
        }
    }

    func jobStatus(id: String) async -> JobStatus? {
        do {
            return try await client.job(id: id)
        } catch {
            return nil
        }
    }

    /// Оркестрация импорта файла: чтение в фоне, upload, поллинг статуса задачи
    /// с таймаутом и отменой. View остаётся рендером очереди и прогресса
    /// (docs/audit/ui.md V7/V8).
    func importFile(from url: URL, into item: ImportItem) async {
        let accessed = url.startAccessingSecurityScopedResource()
        defer {
            if accessed { url.stopAccessingSecurityScopedResource() }
        }
        do {
            // Чтение файла целиком — в фоне, не на MainActor.
            let data = try await Task.detached(priority: .userInitiated) {
                try Data(contentsOf: url)
            }.value
            guard !Task.isCancelled else { return }

            guard let job = await upload(filename: url.lastPathComponent, data: data) else {
                item.markFailed(L10n.importFailed)
                return
            }
            for _ in 0..<30 {
                try Task.checkCancellation()
                try await Task.sleep(for: .seconds(1))
                guard let status = await jobStatus(id: job.id) else {
                    item.markFailed(L10n.serverImportFailed)
                    return
                }
                item.progress = status.progress
                switch status.status {
                case "done":
                    item.markDone()
                    return
                case "failed":
                    item.markFailed(L10n.serverImportFailed)
                    return
                default:
                    continue
                }
            }
            item.markFailed(L10n.importTimedOut)
        } catch is CancellationError {
            return
        } catch {
            item.markFailed(L10n.importFailed)
        }
    }

    private func resetAllData() {
        albums = []
        artists = []
        tracks = []
        playlists = []
        providers = []
        favTracks = []
        favAlbums = []
        favPlaylists = []
        recentPlays = []
        recommendations = []
        profile = nil
        searchResults = []
        packs = []
        quotas = []

        albumsState = .idle
        artistsState = .idle
        tracksState = .idle
        playlistsState = .idle
        providersState = .idle
        favoritesState = .idle
        recentPlaysState = .idle
        recommendationsState = .idle
        profileState = .idle
        searchState = .idle
        packsState = .idle
        quotasState = .idle
    }
}
