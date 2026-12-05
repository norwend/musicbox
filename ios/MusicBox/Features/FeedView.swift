import SwiftUI

/// Вкладка «Лента»: рекомендации альбомов, недавно прослушанное,
/// карточки аддонов. Пока заглушка.
struct FeedView: View {
    var body: some View {
        NavigationStack {
            ContentUnavailableView(
                "Лента пуста",
                systemImage: "sparkles.rectangle.stack",
                description: Text("Здесь появятся рекомендации альбомов, недавно прослушанное и карточки аддонов."))
                .navigationTitle("Лента")
        }
    }
}
