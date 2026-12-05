import SwiftUI

/// Вкладка «Избранное»: верхние 2/3 — список треков,
/// нижняя треть — иконки/обложки разделов (Альбомы/Треки/Плейлисты).
struct FavoritesView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        NavigationStack {
            GeometryReader { geometry in
                VStack(spacing: 0) {
                    List(model.tracks) { track in
                        NavigationLink {
                            PlayerView(track: track)
                        } label: {
                            HStack(spacing: 12) {
                                VStack(alignment: .leading, spacing: 2) {
                                    Text(track.title).font(.headline)
                                    Text(track.artist)
                                        .font(.subheadline)
                                        .foregroundStyle(.secondary)
                                }
                                Spacer()
                                Text(timeString(track.duration))
                                    .monospacedDigit()
                                    .foregroundStyle(.secondary)
                            }
                        }
                    }
                    .frame(height: geometry.size.height * 2 / 3)
                    .task { await model.loadTracks() }
                    .refreshable { await model.loadTracks() }

                    HStack(spacing: 16) {
                        NavigationLink {
                            LibraryView()
                        } label: {
                            FavoriteTile(title: "Альбомы", icon: "opticaldisc")
                        }
                        .buttonStyle(.plain)
                        FavoriteTile(title: "Треки", icon: "music.note.list", isActive: true)
                        NavigationLink {
                            PlaylistsView()
                        } label: {
                            FavoriteTile(title: "Плейлисты", icon: "list.bullet")
                        }
                        .buttonStyle(.plain)
                    }
                    .padding()
                    .frame(height: geometry.size.height / 3)
                }
            }
            .navigationTitle("Избранное")
        }
    }

    private func timeString(_ seconds: Int) -> String {
        String(format: "%d:%02d", seconds / 60, seconds % 60)
    }
}

/// Плитка раздела в нижней трети «Избранного».
private struct FavoriteTile: View {
    let title: String
    let icon: String
    var isActive = false

    var body: some View {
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
}
