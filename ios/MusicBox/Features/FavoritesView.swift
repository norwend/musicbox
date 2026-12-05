import SwiftUI

/// Вкладка «Избранное»: три сегмента — Альбомы / Треки / Плейлисты. Пока заглушки.
struct FavoritesView: View {
    private enum FavoritesSection: String, CaseIterable, Identifiable {
        case albums = "Альбомы"
        case tracks = "Треки"
        case playlists = "Плейлисты"

        var id: String { rawValue }

        var icon: String {
            switch self {
            case .albums: "opticaldisc"
            case .tracks: "music.note.list"
            case .playlists: "list.bullet"
            }
        }
    }

    @State private var section: FavoritesSection = .albums

    var body: some View {
        NavigationStack {
            VStack(spacing: 0) {
                Picker("Раздел", selection: $section) {
                    ForEach(FavoritesSection.allCases) { section in
                        Text(section.rawValue).tag(section)
                    }
                }
                .pickerStyle(.segmented)
                .padding(.horizontal)
                .padding(.vertical, 8)

                ContentUnavailableView(
                    "Пока пусто",
                    systemImage: section.icon,
                    description: Text("Избранные \(section.rawValue.lowercased()) появятся здесь."))
                Spacer()
            }
            .navigationTitle("Избранное")
        }
    }
}
