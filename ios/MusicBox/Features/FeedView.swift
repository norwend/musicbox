import SwiftUI

/// Вкладка «Лента»: хабы, рекомендации альбомов, недавно прослушанное,
/// карточки аддонов. Пока заглушки.
struct FeedView: View {
    var body: some View {
        NavigationStack {
            List {
                Section("Хабы") {
                    NavigationLink { PlaceholderScreen(title: "Хабы") } label: {
                        Label("Мои пространства", systemImage: "square.grid.2x2")
                    }
                }
                Section {
                    ContentUnavailableView(
                        "Лента пуста",
                        systemImage: "sparkles.rectangle.stack",
                        description: Text("Здесь появятся рекомендации альбомов, недавно прослушанное и карточки аддонов."))
                        .listRowBackground(Color.clear)
                }
            }
            .navigationTitle("Лента")
        }
    }
}
