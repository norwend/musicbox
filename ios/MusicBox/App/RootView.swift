import SwiftUI

/// Каркас приложения: три вкладки + мини-плеер поверх.
/// Наполнение вкладок реальными данными — следующими шагами.
struct RootView: View {
    @Environment(AppModel.self) private var model
    @State private var player = PlayerState()
    @State private var showSetup = !UserDefaults.standard.bool(forKey: "serverSetupDone")

    var body: some View {
        TabView {
            FeedView()
                .tabItem { Label("Лента", systemImage: "sparkles.rectangle.stack") }
            FavoritesView()
                .tabItem { Label("Избранное", systemImage: "heart") }
            ServerView()
                .tabItem { Label("Сервер", systemImage: "server.rack") }
        }
        .overlay(alignment: .bottom) {
            MiniPlayerView()
                .padding(.horizontal, 12)
                .padding(.bottom, 60)  // «таблетка» парит над tab bar
        }
        .environment(player)
        .sheet(isPresented: $showSetup) {
            NavigationStack { ConnectionView() }
        }
    }
}
