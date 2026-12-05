import SwiftUI

// MARK: - Кнопка избранного (тап-таргет ≥44 pt + VoiceOver)

struct FavoriteButton: View {
    let isFavorite: Bool
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Image(systemName: isFavorite ? "heart.fill" : "heart")
                .foregroundStyle(.tint)
                .frame(minWidth: 44, minHeight: 44)
                .contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        .accessibilityLabel(isFavorite ? L10n.removeFromFavorites : L10n.addToFavorites)
    }
}

// MARK: - Строка трека (контент для NavigationLink; сердечко добавляется рядом)

struct TrackRow: View {
    let track: Track

    var body: some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 2) {
                Text(track.title)
                    .font(.headline)
                    .foregroundStyle(.primary)
                Text(track.artist)
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            }
            Spacer()
            Text(DurationFormat.string(track.duration))
                .monospacedDigit()
                .foregroundStyle(.secondary)
                .accessibilityLabel(DurationFormat.string(track.duration))
        }
        .frame(minHeight: 44)
        .contentShape(Rectangle())
    }
}

// MARK: - Плитка и сетка альбомов

struct AlbumTile: View {
    let album: Album
    let coverURL: URL?
    let token: String

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            ArtworkView(url: coverURL, token: token, placeholderIcon: "opticaldisc")
                .aspectRatio(1, contentMode: .fit)
                .clipShape(RoundedRectangle(cornerRadius: 12))
            Text(album.title)
                .font(.subheadline.weight(.semibold))
                .lineLimit(1)
                .foregroundStyle(.primary)
            Text(album.artist)
                .font(.caption)
                .lineLimit(1)
                .foregroundStyle(.secondary)
        }
    }
}

struct AlbumGrid: View {
    @Environment(AppModel.self) private var model
    let albums: [Album]

    private let columns = [GridItem(.adaptive(minimum: 150), spacing: 16)]

    var body: some View {
        LazyVGrid(columns: columns, spacing: 20) {
            ForEach(albums) { album in
                NavigationLink(value: album) {
                    AlbumTile(
                        album: album,
                        coverURL: model.artworkURL(for: album.coverUrl),
                        token: model.token)
                }
                .buttonStyle(.plain)
            }
        }
        .padding(.horizontal)
    }
}

// MARK: - Состояние экрана (загрузка / ошибка / пусто)

struct StatusOverlay: View {
    let state: LoadState
    let isEmpty: Bool
    let emptyTitle: String
    let emptySystemImage: String
    let emptyDescription: Text?

    var body: some View {
        Group {
            switch state {
            case .loading where isEmpty:
                ProgressView()
            case .failed(let message):
                ContentUnavailableView {
                    Label(L10n.error, systemImage: "exclamationmark.triangle")
                } description: {
                    Text(message)
                }
            default:
                if isEmpty {
                    ContentUnavailableView(
                        emptyTitle,
                        systemImage: emptySystemImage,
                        description: emptyDescription)
                }
            }
        }
    }
}
