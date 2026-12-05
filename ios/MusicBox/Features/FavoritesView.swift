import SwiftUI

/// Вкладка «Избранное»: верхние 2/3 — избранные треки,
/// нижняя треть — иконки/обложки разделов (Альбомы/Треки/Плейлисты).
struct FavoritesView: View {
    var body: some View {
        NavigationStack {
            GeometryReader { geometry in
                VStack(spacing: 0) {
                    ContentUnavailableView(
                        "Избранные треки",
                        systemImage: "music.note.list",
                        description: Text("Здесь будет список любимых треков."))
                        .frame(height: geometry.size.height * 2 / 3)

                    HStack(spacing: 16) {
                        FavoriteSectionButton(title: "Альбомы", icon: "opticaldisc")
                        FavoriteSectionButton(title: "Треки", icon: "music.note.list", isActive: true)
                        FavoriteSectionButton(title: "Плейлисты", icon: "list.bullet")
                    }
                    .padding()
                    .frame(height: geometry.size.height / 3)
                }
            }
            .navigationTitle("Избранное")
        }
    }
}

private struct FavoriteSectionButton: View {
    let title: String
    let icon: String
    var isActive = false

    var body: some View {
        NavigationLink {
            PlaceholderScreen(title: title)
        } label: {
            VStack(spacing: 8) {
                RoundedRectangle(cornerRadius: 12)
                    .fill(isActive ? AnyShapeStyle(.tint.opacity(0.25)) : AnyShapeStyle(.quaternary))
                    .frame(width: 72, height: 72)
                    .overlay(Image(systemName: icon).font(.title)
                    .foregroundStyle(isActive ? AnyShapeStyle(.tint) : AnyShapeStyle(.secondary)))
                Text(title)
                    .font(.caption)
            }
        }
        .buttonStyle(.plain)
    }
}
