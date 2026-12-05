import SwiftUI

/// Вкладка «Лента»: недавно прослушанные, хабы, рекомендации альбомов,
/// карточки аддонов. Пока заглушки.
struct FeedView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        NavigationStack {
            List {
                if !model.recentPlays.isEmpty {
                    Section("Недавно прослушанные") {
                        ForEach(model.recentPlays) { play in
                            NavigationLink {
                                PlayerView(track: play.track)
                            } label: {
                                HStack {
                                    VStack(alignment: .leading) {
                                        Text(play.track.title)
                                        Text(play.track.artist)
                                            .font(.caption)
                                            .foregroundStyle(.secondary)
                                    }
                                    Spacer()
                                    Text(play.playedAt.prefix(16))
                                        .font(.caption2)
                                        .foregroundStyle(.secondary)
                                }
                            }
                        }
                    }
                }
                if !model.recommendations.isEmpty {
                    Section("Рекомендации") {
                        ForEach(model.recommendations) { card in
                            HStack(spacing: 12) {
                                Image(systemName: "sparkles")
                                VStack(alignment: .leading) {
                                    Text(card.track)
                                    Text(card.artist + " · " + card.reason)
                                        .font(.caption)
                                        .foregroundStyle(.secondary)
                                }
                            }
                        }
                    }
                }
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
            .task {
                await model.loadRecentPlays()
                await model.loadRecommendations()
            }
            .refreshable {
                await model.loadRecentPlays()
                await model.loadRecommendations()
            }
        }
    }
}
