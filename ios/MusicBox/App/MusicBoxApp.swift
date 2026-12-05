import SwiftUI

@main
struct MusicBoxApp: App {
    @State private var model = AppModel(
        baseURL: UserDefaults.standard.string(forKey: "serverBaseURL") ?? "http://127.0.0.1:18080",
        token: UserDefaults.standard.string(forKey: "serverToken") ?? "musicbox-dev")

    var body: some Scene {
        WindowGroup {
            RootView()
                .environment(model)
        }
    }
}

@Observable
@MainActor
final class AppModel {
    private(set) var client: CoreClient
    var token: String {
        didSet { UserDefaults.standard.set(token, forKey: "serverToken") }
    }
    var baseURL: String {
        didSet { UserDefaults.standard.set(baseURL, forKey: "serverBaseURL") }
    }

    var albums: [Album] = []
    var tracks: [Track] = []
    var playlists: [Playlist] = []
    var providers: [Provider] = []
    var favTracks: [Track] = []
    var favAlbums: [Album] = []
    var favPlaylists: [Playlist] = []
    var recentPlays: [RecentPlay] = []
    var recommendations: [RecommendationCard] = []
    var profile: Profile?
    var isLoading = false
    var errorMessage: String?

    init(baseURL: String, token: String) {
        self.baseURL = baseURL
        self.token = token
        self.client = CoreClient(baseURL: baseURL, token: token)
    }

    /// Переподключение к другому серверу (экран «Подключение»).
    func updateConnection(baseURL: String, token: String) {
        self.baseURL = baseURL
        self.token = token
        self.client = CoreClient(baseURL: baseURL, token: token)
    }

    /// Обложки/артворк приходят относительным путём (/api/v1/artwork/1) — резолвим от baseURL.
    func artworkURL(for path: String?) -> URL? {
        guard let path else { return nil }
        return URL(string: path, relativeTo: URL(string: baseURL))
    }

    func loadAlbums() async {
        let client = self.client
        isLoading = true
        defer { isLoading = false }
        do {
            albums = try await Task.detached { try client.albums(sort: "title") }.value
            errorMessage = nil
        } catch {
            errorMessage = error.localizedDescription
        }
    }

    func loadTracks() async {
        let client = self.client
        isLoading = true
        defer { isLoading = false }
        do {
            tracks = try await Task.detached { try client.tracks() }.value
            errorMessage = nil
        } catch {
            errorMessage = error.localizedDescription
        }
    }

    func loadPlaylists() async {
        let client = self.client
        isLoading = true
        defer { isLoading = false }
        do {
            playlists = try await Task.detached { try client.playlists() }.value
            errorMessage = nil
        } catch {
            errorMessage = error.localizedDescription
        }
    }

    func loadProviders() async {
        let client = self.client
        isLoading = true
        defer { isLoading = false }
        do {
            providers = try await Task.detached { try client.providers() }.value
            errorMessage = nil
        } catch {
            errorMessage = error.localizedDescription
        }
    }

    func loadFavorites() async {
        let client = self.client
        isLoading = true
        defer { isLoading = false }
        do {
            let favorites = try await Task.detached { try client.favorites() }.value
            favTracks = favorites.tracks
            favAlbums = favorites.albums
            favPlaylists = favorites.playlists
            errorMessage = nil
        } catch {
            errorMessage = error.localizedDescription
        }
    }

    func loadRecentPlays() async {
        let client = self.client
        isLoading = true
        defer { isLoading = false }
        do {
            recentPlays = try await Task.detached { try client.playsRecent(limit: 20) }.value
            errorMessage = nil
        } catch {
            errorMessage = error.localizedDescription
        }
    }

    /// Профиль владельца сервера (mbcoreProfile); ошибка — в errorMessage.
    func loadProfile() async {
        let client = self.client
        isLoading = true
        defer { isLoading = false }
        do {
            profile = try await Task.detached { try client.profile() }.value
            errorMessage = nil
        } catch {
            errorMessage = error.localizedDescription
        }
    }

    /// Смена отображаемого имени владельца. При успехе локальное имя обновляется,
    /// при ошибке текст кладётся в errorMessage; возвращается результат.
    func saveProfile(displayName: String) async -> Bool {
        let client = self.client
        do {
            try await Task.detached { try client.profileSet(displayName: displayName) }.value
            profile?.displayName = displayName
            errorMessage = nil
            return true
        } catch {
            errorMessage = error.localizedDescription
            return false
        }
    }

    /// Загрузка файла на сервер; при ошибке текст кладётся в errorMessage, возвращается nil.
    func upload(filename: String, data: Data) async -> UploadJob? {
        let client = self.client
        do {
            let job = try await Task.detached {
                try client.upload(filename: filename, data: data)
            }.value
            errorMessage = nil
            return job
        } catch {
            errorMessage = error.localizedDescription
            return nil
        }
    }

    /// Статус задачи импорта; при ошибке текст кладётся в errorMessage, возвращается nil.
    func jobStatus(id: String) async -> JobStatus? {
        let client = self.client
        do {
            let status = try await Task.detached { try client.job(id: id) }.value
            errorMessage = nil
            return status
        } catch {
            errorMessage = error.localizedDescription
            return nil
        }
    }

    /// Рекомендации для первого трека библиотеки (limit 5).
    /// Если треки ещё не загружены — сначала loadTracks(); пустая библиотека — без запроса.
    func loadRecommendations() async {
        if tracks.isEmpty {
            await loadTracks()
        }
        guard !tracks.isEmpty else { return }
        let trackId = tracks[0].id
        let client = self.client
        do {
            recommendations = try await Task.detached {
                try client.recommendations(trackId: trackId, limit: 5)
            }.value
            errorMessage = nil
        } catch {
            errorMessage = error.localizedDescription
        }
    }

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

    /// Переключение избранного на сервере + локальное обновление списков.
    func toggleFavorite(kind: String, id: String) async {
        let client = self.client
        do {
            let on = !isFavorite(kind: kind, id: id)
            try await Task.detached { try client.favoriteSet(kind: kind, id: id, on: on) }.value
            switch kind {
            case "album":
                if on {
                    if let album = albums.first(where: { String($0.id) == id }) {
                        favAlbums.append(album)
                    } else {
                        await loadFavorites()  // объект не найден локально — синхронизируемся с сервером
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
            errorMessage = error.localizedDescription
        }
    }

    /// Включение/выключение провайдера (аддона) на сервере.
    func setProviderEnabled(id: String, enabled: Bool) async {
        let client = self.client
        do {
            try await Task.detached { try client.setProviderEnabled(id: id, enabled: enabled) }.value
            if let index = providers.firstIndex(where: { $0.id == id }) {
                providers[index].enabled = enabled
            }
        } catch {
            errorMessage = error.localizedDescription
        }
    }
}
