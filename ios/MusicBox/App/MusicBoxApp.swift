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
