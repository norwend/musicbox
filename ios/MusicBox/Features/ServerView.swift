import SwiftUI

/// Вкладка «Сервер»: мосты, пространства (хабы), профиль, настройки, импорт.
/// Пока навигация по заглушкам.
struct ServerView: View {
    var body: some View {
        NavigationStack {
            List {
                Section("Подключение") {
                    NavigationLink { ConnectionView() } label: {
                        Label("Подключение к серверу", systemImage: "network")
                    }
                }
                Section("Мосты") {
                    NavigationLink { PlaceholderScreen(title: "Telegram") } label: {
                        Label("Telegram", systemImage: "paperplane")
                    }
                    NavigationLink { PlaceholderScreen(title: "XMPP") } label: {
                        Label("XMPP", systemImage: "message")
                    }
                }
                Section("Пространства (хабы)") {
                    NavigationLink { PlaceholderScreen(title: "Хабы") } label: {
                        Label("Мои пространства", systemImage: "square.grid.2x2")
                    }
                }
                Section("Профиль") {
                    NavigationLink { PlaceholderScreen(title: "Профиль") } label: {
                        Label("Профиль", systemImage: "person.crop.circle")
                    }
                }
                Section("Сервер") {
                    NavigationLink { PlaceholderScreen(title: "Аддоны") } label: {
                        Label("Аддоны", systemImage: "puzzlepiece.extension")
                    }
                    NavigationLink { PlaceholderScreen(title: "Импорт") } label: {
                        Label("Получить треки извне", systemImage: "square.and.arrow.down")
                    }
                }
            }
            .navigationTitle("Сервер")
        }
    }
}

/// Универсальная заглушка для будущих экранов.
struct PlaceholderScreen: View {
    let title: String

    var body: some View {
        ContentUnavailableView(
            title,
            systemImage: "hammer",
            description: Text("Экран в разработке — заглушка каркаса."))
            .navigationTitle(title)
    }
}
