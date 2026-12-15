import SwiftUI

/// Каркас приложения: вкладки Лента | Избранное | Сервер | Поиск (UIX-1-1) +
/// мини-плеер над таб-баром.
struct RootView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.scenePhase) private var scenePhase
    @State private var showPlayer = false

    var body: some View {
        Group {
            if #available(iOS 26.1, *) {
                // BUG-8 follow-up: на iOS 26.1 пустой аксессуар больше не скрывается
                // сам — видимостью управляет isEnabled (Apple, iOS 26.1+).
                tabs
                    .tabViewBottomAccessory(isEnabled: hasAccessory) {
                        accessory
                    }
            } else {
                // iOS 26.0: прежний модификатор — пустое содержимое не показывается.
                tabs
                    .tabViewBottomAccessory {
                        accessory
                    }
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
        // AUTH-7 / UIX-12: вход логином/паролем вместо ConnectionView-шита;
        // показывается на первом запуске или после 401 (requireLogin).
        .fullScreenCover(isPresented: loginPresented) {
            NavigationStack { LoginView() }
        }
        // Окружение для вкладок: PlayerView пушится в NavigationStack внутри Tab.
        // Применяем после safeAreaInset/sheet — контент этих модификаторов
        // не наследует environment, навешенный до них.
        .environment(model.player)
        // Тема оформления (UIX-11-1): для .system возвращается nil — системная тема.
        .preferredColorScheme(model.appearance.colorScheme)
        .onChange(of: model.player.currentTrack) { _, track in
            // UIX-1-3: если трека нет (stop/конец очереди) — лист закрывается сам.
            if track == nil { showPlayer = false }
        }
        // LOG-4: смена scenePhase (active/inactive/background) — в лог приложения.
        .onChange(of: scenePhase) { _, phase in
            model.log.append("app", "scene → \(phase)")
        }
    }

    /// AUTH-7: экран входа на первом запуске (`!isSetupDone`) или после 401
    /// (`requireLogin`). Сеть/состояние меняет AppModel, поэтому setter пустой.
    private var loginPresented: Binding<Bool> {
        // Явное чтение в body-области: SwiftUI-наблюдение @Observable должно
        // перерисовать RootView при смене requireLogin/isSetupDone.
        let _ = model.requireLogin
        let _ = model.isSetupDone
        return Binding(
            get: { model.requireLogin || !model.isSetupDone },
            set: { _ in }
        )
    }

    /// Есть ли что показывать в системном аксессуаре: мини-плеер или тост.
    private var hasAccessory: Bool {
        model.player.currentTrack != nil || model.toast != nil
    }

    /// Вкладки без аксессуара: аксессуар навешивается в `body` с availability-guard.
    private var tabs: some View {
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
    }

    /// Содержимое системного аксессуара (BUG-8): система сама размещает его НАД
    /// таб-баром; зазор ≥ 8 pt обеспечивается `.padding(.bottom, 8)`. Контент
    /// аксессуара не наследует окружение, применённое к модифицируемому виду:
    /// без явного environment(model.player) первый рендер мини-плеера падает с
    /// assertionFailure в EnvironmentValues.subscript (crash log EXC_BREAKPOINT /
    /// EnvironmentBox.update → MiniPlayerView).
    @ViewBuilder
    private var accessory: some View {
        if model.player.currentTrack != nil || model.toast != nil {
            // BUG-8 follow-up: систему устраивает собственный вертикальный инсет
            // аксессуара — верхний/нижний паддинг не добавляем, чтобы контент был
            // ровно по центру капсулы (без смещения вверх/вниз).
            VStack(spacing: 8) {
                if model.player.currentTrack != nil {
                    // BUG-8 follow-up: фон/капсулу в аксессуаре даёт система —
                    // собственное стекло и внешний 28-паддинг не нужны.
                    MiniPlayerView(onTap: { showPlayer = true }, inAccessory: true)
                        .environment(model.player)
                }
                // Тост UIX-10-4 — внизу, ниже мини-плеера (или один, если плеер скрыт).
                if let toast = model.toast {
                    ToastView(message: toast).padding(.horizontal, 28)
                }
            }
        }
    }
}
