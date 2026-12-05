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
    let artworkID: String?

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            ArtworkView(artworkID: artworkID, placeholderIcon: "opticaldisc")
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
                NavigationLink {
                    AlbumView(album: album)
                } label: {
                    AlbumTile(
                        album: album,
                        artworkID: model.artworkID(forAlbum: album))
                }
                .buttonStyle(.plain)
            }
        }
        .padding(.horizontal)
    }
}

// MARK: - Баннер ошибки (UIX-13-1)

/// Глобальный/локальный баннер ошибки по ui-spec §14: иконка, текст, опциональные
/// «Повторить» и закрытие. Показывается при непустом контенте, не перекрывая строки.
struct ErrorBanner: View {
    let message: String
    var onRetry: (() -> Void)? = nil
    var onClose: (() -> Void)? = nil

    var body: some View {
        HStack(spacing: 8) {
            Image(systemName: "exclamationmark.triangle")
                .foregroundStyle(.red)
            Text(message)
                .font(.footnote)
                .lineLimit(2)
            Spacer()
            if let onRetry {
                Button(L10n.errorRetry, action: onRetry)
                    .font(.footnote.bold())
            }
            if let onClose {
                Button(action: onClose) {
                    Image(systemName: "xmark")
                        .font(.footnote)
                }
                .accessibilityLabel(L10n.errorClose)
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 8)
        .background {
            RoundedRectangle(cornerRadius: 12)
                .fill(.red.opacity(0.12))
        }
        .overlay {
            RoundedRectangle(cornerRadius: 12)
                .stroke(.red.opacity(0.25), lineWidth: 1)
        }
        .padding(.horizontal, 16)
    }
}

// MARK: - Состояние экрана (загрузка / ошибка / пусто)

/// Состояние экрана по BUG-4/UIX-15:
/// - загрузка при пустом контенте — `ProgressView`;
/// - ошибка при пустом контенте — полноэкранный `ContentUnavailableView` + «Повторить»;
/// - ошибка при непустом контенте и `bannerOnNonEmpty` — баннер UIX-13 (НЕ overlay,
///   размещается вызывающим через `safeAreaInset(edge: .top)`/секцию, см. `statusOverlay`);
/// - иначе пусто — `ContentUnavailableView`.
struct StatusOverlay: View {
    let state: LoadState
    let isEmpty: Bool
    let emptyTitle: String
    let emptySystemImage: String
    let emptyDescription: Text?
    var retry: (() -> Void)? = nil
    var bannerOnNonEmpty: Bool = true

    var body: some View {
        Group {
            switch state {
            case .loading where isEmpty:
                ProgressView()
            case .failed(let message) where isEmpty:
                ContentUnavailableView {
                    Label(L10n.error, systemImage: "exclamationmark.triangle")
                } description: {
                    Text(message)
                } actions: {
                    if let retry {
                        Button(L10n.errorRetry, action: retry)
                    }
                }
            case .failed(let message) where !isEmpty && bannerOnNonEmpty:
                ErrorBanner(message: message, onRetry: retry)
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

extension View {
    /// Полный статус экрана: `StatusOverlay` для загрузки/пустоты/полноэкранной ошибки
    /// кладётся в `overlay`, а баннер ошибки при непустом контенте — в
    /// `safeAreaInset(edge: .top)`, чтобы не перекрывать строки (BUG-4, UIX-13-2).
    @MainActor
    func statusOverlay(_ status: StatusOverlay) -> some View {
        self
            .overlay {
                StatusOverlay(
                    state: status.state,
                    isEmpty: status.isEmpty,
                    emptyTitle: status.emptyTitle,
                    emptySystemImage: status.emptySystemImage,
                    emptyDescription: status.emptyDescription,
                    retry: status.retry,
                    bannerOnNonEmpty: false)
            }
            .safeAreaInset(edge: .top, spacing: 0) {
                if status.bannerOnNonEmpty, !status.isEmpty, status.state.errorMessage != nil {
                    StatusOverlay(
                        state: status.state,
                        isEmpty: status.isEmpty,
                        emptyTitle: status.emptyTitle,
                        emptySystemImage: status.emptySystemImage,
                        emptyDescription: status.emptyDescription,
                        retry: status.retry,
                        bannerOnNonEmpty: true)
                }
            }
    }
}
