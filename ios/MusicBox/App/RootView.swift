import SwiftUI

/// Каркас приложения: вкладки (Библиотека — главная) + мини-плеер над таб-баром.
struct RootView: View {
    @Environment(AppModel.self) private var model
    @State private var player = PlayerState()
    @State private var showPlayer = false
    @State private var showSetup = false

    var body: some View {
        TabView {
            Tab(L10n.library, systemImage: "opticaldisc") {
                LibraryView()
            }
            Tab(L10n.feed, systemImage: "sparkles.rectangle.stack") {
                FeedView()
            }
            Tab(L10n.favorites, systemImage: "heart") {
                FavoritesView()
            }
            Tab(L10n.settings, systemImage: "server.rack") {
                ServerView()
            }
        }
        .environment(player)
        .safeAreaInset(edge: .bottom, spacing: 0) {
            if player.currentTrack != nil {
                MiniPlayerView(onTap: { showPlayer = true })
                    .padding(.horizontal, 12)
                    .padding(.bottom, 4)
            }
        }
        .sheet(isPresented: $showPlayer) {
            NavigationStack {
                if let track = player.currentTrack {
                    PlayerView(track: track)
                        .toolbar {
                            ToolbarItem(placement: .topBarTrailing) {
                                Button(L10n.done) { showPlayer = false }
                            }
                        }
                } else {
                    Text(L10n.nothingPlaying)
                }
            }
            .environment(player)
        }
        .sheet(isPresented: $showSetup) {
            NavigationStack { ConnectionView() }
        }
        .onAppear {
            showSetup = !model.isSetupDone
        }
    }
}
