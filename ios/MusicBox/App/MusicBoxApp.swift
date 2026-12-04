import SwiftUI

@main
struct MusicBoxApp: App {
    @State private var model = AppModel(
        baseURL: UserDefaults.standard.string(forKey: "serverBaseURL") ?? "http://127.0.0.1:18080",
        token: UserDefaults.standard.string(forKey: "serverToken") ?? "musicbox-dev")

    var body: some Scene {
        WindowGroup {
            LibraryView()
                .environment(model)
        }
    }
}

@Observable
@MainActor
final class AppModel {
    let client: MBCoreClient
    let token: String

    var albums: [Album] = []
    var isLoading = false
    var errorMessage: String?

    init(baseURL: String, token: String) {
        self.client = MBCoreClient(baseURL: baseURL, token: token)
        self.token = token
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
