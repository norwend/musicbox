import SwiftUI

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

/// Модель приложения: сервер, токен, коллекции и per-resource состояние загрузки.
/// Бизнес-логика — в mbcore (C-API); здесь — только состояние и биндинги для SwiftUI.
@Observable
@MainActor
final class AppModel {
    private enum Keys {
        static let baseURL = "serverBaseURL"
        static let token = "serverToken"
        static let setupDone = "serverSetupDone"
    }

    private(set) var client: CoreClient

    var baseURL: String {
        didSet { UserDefaults.standard.set(baseURL, forKey: Keys.baseURL) }
    }
    private(set) var token: String

    var isSetupDone: Bool {
        didSet { UserDefaults.standard.set(isSetupDone, forKey: Keys.setupDone) }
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

    // MARK: Состояния загрузки (per-resource)
    private(set) var albumsState: LoadState = .idle
    private(set) var artistsState: LoadState = .idle
    private(set) var tracksState: LoadState = .idle
    private(set) var playlistsState: LoadState = .idle
    private(set) var providersState: LoadState = .idle
    private(set) var favoritesState: LoadState = .idle
    private(set) var recentPlaysState: LoadState = .idle
    private(set) var recommendationsState: LoadState = .idle
    private(set) var profileState: LoadState = .idle
    private(set) var searchState: LoadState = .idle

    init() {
        let url = UserDefaults.standard.string(forKey: Keys.baseURL) ?? "http://127.0.0.1:18080"
        let storedToken = KeychainStore.read(Keys.token) ?? "musicbox-dev"
        self.baseURL = url
        self.token = storedToken
        self.client = CoreClient(baseURL: url, token: storedToken)
        self.isSetupDone = UserDefaults.standard.bool(forKey: Keys.setupDone)
    }

    /// Проверка и переподключение к серверу. Вся проверка — в модели (не во View).
    @discardableResult
    func connect(baseURL: String, token: String) async -> Bool {
        let probe = CoreClient(baseURL: baseURL, token: token)
        do {
            _ = try await probe.albums(sort: "title")
        } catch {
            return false
        }
        self.baseURL = baseURL
        self.token = token
        KeychainStore.save(token, for: Keys.token)
        self.client = CoreClient(baseURL: baseURL, token: token)
        isSetupDone = true
        resetAllData()
        return true
    }

    /// Резолв относительного пути обложки от baseURL (транспортная забота,
    /// которой в идеале занимается mbcore; см. docs/audit/ui.md V5).
    func artworkURL(for path: String?) -> URL? {
        guard let path, !path.isEmpty else { return nil }
        return URL(string: path, relativeTo: URL(string: baseURL))?.absoluteURL
    }

    /// Обложка альбома трека (tracks отдают `cover_url: null` — смотрим альбом).
    func coverURL(forTrack track: Track) -> URL? {
        artworkURL(for: albums.first(where: { $0.id == track.albumId })?.coverUrl)
    }

    // MARK: Загрузка коллекций

    func loadAlbums() async {
        albumsState = .loading
        do {
            albums = try await client.albums(sort: "title")
            albumsState = .loaded
        } catch {
            albumsState = .failed(L10n.message(for: error))
        }
    }

    func loadArtists() async {
        artistsState = .loading
        do {
            artists = try await client.artists()
            artistsState = .loaded
        } catch {
            artistsState = .failed(L10n.message(for: error))
        }
    }

    func loadTracks() async {
        tracksState = .loading
        do {
            tracks = try await client.tracks()
            tracksState = .loaded
        } catch {
            tracksState = .failed(L10n.message(for: error))
        }
    }

    func loadPlaylists() async {
        playlistsState = .loading
        do {
            playlists = try await client.playlists()
            playlistsState = .loaded
        } catch {
            playlistsState = .failed(L10n.message(for: error))
        }
    }

    func loadProviders() async {
        providersState = .loading
        do {
            providers = try await client.providers()
            providersState = .loaded
        } catch {
            providersState = .failed(L10n.message(for: error))
        }
    }

    func loadFavorites() async {
        favoritesState = .loading
        do {
            let favorites = try await client.favorites()
            favTracks = favorites.tracks
            favAlbums = favorites.albums
            favPlaylists = favorites.playlists
            favoritesState = .loaded
        } catch {
            favoritesState = .failed(L10n.message(for: error))
        }
    }

    func loadRecentPlays() async {
        recentPlaysState = .loading
        do {
            recentPlays = try await client.playsRecent(limit: 20)
            recentPlaysState = .loaded
        } catch {
            recentPlaysState = .failed(L10n.message(for: error))
        }
    }

    func loadProfile() async {
        profileState = .loading
        do {
            profile = try await client.profile()
            profileState = .loaded
        } catch {
            profileState = .failed(L10n.message(for: error))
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

    /// Рекомендации для библиотеки. Выбор seed-трека должен жить в mbcore
    /// (docs/audit/ui.md V3); до появления серверного эндпоинта «рекомендации для
    /// библиотеки» seed берётся здесь как наименьшее зло.
    func loadRecommendations() async {
        if tracks.isEmpty {
            await loadTracks()
        }
        guard !tracks.isEmpty else {
            recommendations = []
            recommendationsState = .loaded
            return
        }
        recommendationsState = .loading
        do {
            recommendations = try await client.recommendations(trackId: tracks[0].id, limit: 5)
            recommendationsState = .loaded
        } catch {
            recommendationsState = .failed(L10n.message(for: error))
        }
    }

    func saveProfile(displayName: String) async -> Bool {
        do {
            try await client.profileSet(displayName: displayName)
            profile?.displayName = displayName
            return true
        } catch {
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
            return false
        }
    }

    // MARK: Избранное

    func isFavorite(kind: String, id: String) -> Bool {
        switch kind {
        case "album":
            return favAlbums.contains { String($0.id) == id }
        case "playlist":
            return favPlaylists.contains { $0.id == id }
        default:
            return favTracks.contains { String($0.id) == id }
        }
    }

    /// Оптимистичное переключение избранного. Полноценный cached-favorites + откат —
    /// ответственность mbcore (docs/audit/ui.md U2); здесь — синхронизация UI-списков.
    func toggleFavorite(kind: String, id: String) async {
        do {
            let on = !isFavorite(kind: kind, id: id)
            try await client.favoriteSet(kind: kind, id: id, on: on)
            switch kind {
            case "album":
                if on {
                    if let album = albums.first(where: { String($0.id) == id }) {
                        favAlbums.append(album)
                    } else {
                        await loadFavorites()
                    }
                } else {
                    favAlbums.removeAll { String($0.id) == id }
                }
            case "playlist":
                if on {
                    if let playlist = playlists.first(where: { $0.id == id }) {
                        favPlaylists.append(playlist)
                    } else {
                        await loadFavorites()
                    }
                } else {
                    favPlaylists.removeAll { $0.id == id }
                }
            default:
                if on {
                    if let track = tracks.first(where: { String($0.id) == id }) {
                        favTracks.append(track)
                    } else {
                        await loadFavorites()
                    }
                } else {
                    favTracks.removeAll { String($0.id) == id }
                }
            }
        } catch {
            favoritesState = .failed(L10n.message(for: error))
        }
    }

    // MARK: Импорт

    func upload(filename: String, data: Data) async -> UploadJob? {
        do {
            return try await client.upload(filename: filename, data: data)
        } catch {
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
    }
}
