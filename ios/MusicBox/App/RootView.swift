import SwiftUI

/// Каркас приложения: вкладки Лента | Избранное | Сервер | Поиск (UIX-1-1) +
/// мини-плеер над таб-баром.
struct RootView: View {
    @Environment(AppModel.self) private var model
    @State private var showPlayer = false
    @State private var showSetup = false

    var body: some View {
        TabView {
            Tab(L10n.feed, systemImage: "sparkles.rectangle.stack") {
                FeedView()
            }
            Tab(L10n.favorites, systemImage: "heart") {
                FavoritesView()
            }
            Tab(L10n.settings, systemImage: "server.rack") {
                ServerView()
            }
            Tab(L10n.search, systemImage: "magnifyingglass") {
                SearchTabView()
            }
        }
        // BUG-8: системный аксессуар таб-бара iOS 26 (Xcode 26). Система сама размещает
        // его НАД таб-баром; зазор ≥ 8 pt обеспечивается .padding(.bottom, 8).
        // Контент аксессуара не наследует окружение, применённое к модифицируемому виду:
        // без явного environment(model.player) первый рендер мини-плеера падает с
        // assertionFailure в EnvironmentValues.subscript (crash log EXC_BREAKPOINT /
        // EnvironmentBox.update → MiniPlayerView).
        .tabViewBottomAccessory {
            if model.player.currentTrack != nil || model.toast != nil {
                VStack(spacing: 8) {
                    if model.player.currentTrack != nil {
                        MiniPlayerView(onTap: { showPlayer = true })
                            .environment(model.player)
                            .padding(.horizontal, 28)
                    }
                    // Тост UIX-10-4 — внизу, ниже мини-плеера (или один, если плеер скрыт).
                    if let toast = model.toast {
                        ToastView(message: toast).padding(.horizontal, 28)
                    }
                }
                .padding(.bottom, 8)
            }
        }
        // Глобальный баннер ошибки воспроизведения (UIX-13-2 — safeAreaInset сверху).
        // Автозакрытие через 4 с; повторная ошибка перезапускает отсчёт через task(id:).
        .safeAreaInset(edge: .top, spacing: 0) {
            if let message = model.playbackError {
                ErrorBanner(message: message, onClose: { model.clearPlaybackError() })
                    .task(id: message) {
                        try? await Task.sleep(for: .seconds(4))
                        guard !Task.isCancelled else { return }
                        await model.clearPlaybackError()
                    }
            }
        }
        // UIX-5-7: в плеере нет кнопки «Готово» — закрытие свайпом вниз (системный
        // лист + DragGesture по обложке в PlayerView).
        .sheet(isPresented: $showPlayer) {
            NavigationStack {
                if let track = model.player.currentTrack {
                    PlayerView(track: track)
                } else {
                    Text(L10n.nothingPlaying)
                }
            }
            .environment(model.player)
        }
        .sheet(isPresented: $showSetup) {
            NavigationStack { ConnectionView() }
        }
        // Окружение для вкладок: PlayerView пушится в NavigationStack внутри Tab.
        // Применяем после safeAreaInset/sheet — контент этих модификаторов
        // не наследует environment, навешенный до них.
        .environment(model.player)
        // Тема оформления (UIX-11-1): для .system возвращается nil — системная тема.
        .preferredColorScheme(model.appearance.colorScheme)
        .onAppear {
            showSetup = !model.isSetupDone
        }
    }
}
