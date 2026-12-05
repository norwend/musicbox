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
}
