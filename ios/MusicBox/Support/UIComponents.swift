import SwiftUI
import UIKit

/// PLUG-5: SF Symbol пункта плагина; неизвестное/пустое имя → `ellipsis.circle`.
func pluginSymbolName(_ name: String?) -> String {
    guard let name, !name.isEmpty, UIImage(systemName: name) != nil else {
        return "ellipsis.circle"
    }
    return name
}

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

// MARK: - Строка трека (единое семейство, UIX-14-v2)

/// Единая строка трека для всех списков (UIX-14-v2, BUG-16): состав задаётся
/// флагами по таблице `docs/specs/ui-spec.md` §15. Тап по строке — `playAction`;
/// `onOpenAlbum`/`onOpenArtist`/`onError` — для пунктов меню ⋮ (экраны-владельцы
/// передают свои `navigationDestination`/баннеры).
struct TrackRow: View {
    @Environment(AppModel.self) private var model
    let track: Track
    var showsNumber: Bool = false
    var showsArtwork: Bool = false
    var showsDuration: Bool = false
    var showsFavorite: Bool = false
    var showsMenu: Bool = false
    var trailingText: String? = nil
    var playAction: (() -> Void)? = nil
    var onOpenAlbum: ((Album) -> Void)? = nil
    var onOpenArtist: ((Artist) -> Void)? = nil
    var onError: ((String) -> Void)? = nil

    var body: some View {
        HStack(spacing: 8) {
            if showsNumber {
                Text(String(format: "%02d", track.trackNo))
                    .font(.caption)
                    .monospacedDigit()
                    .foregroundStyle(.secondary)
                    .frame(width: 24, alignment: .trailing)
            }
            if showsArtwork {
                ArtworkView(
                    artworkID: model.artworkID(forTrack: track),
                    placeholderIcon: "music.note")
                    .frame(width: 44, height: 44)
                    .clipShape(RoundedRectangle(cornerRadius: 6))
            }
            VStack(alignment: .leading, spacing: 2) {
                Text(track.title)
                    .font(.body)
                    .lineLimit(1)
                Text(track.artist)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
            }
            .accessibilityElement(children: .combine)
            .accessibilityLabel("\(track.title), \(track.artist)")
            Spacer()
            if let trailingText {
                Text(trailingText)
                    .font(.caption2)
                    .foregroundStyle(.secondary)
            }
            if showsDuration {
                Text(DurationFormat.string(track.duration))
                    .font(.caption2.monospacedDigit())
                    .foregroundStyle(.secondary)
            }
            // Сердечко придвинуто к ⋮ (UIX-14-v2): расстояние в паре — 4 pt.
            if showsFavorite || showsMenu {
                HStack(spacing: 4) {
                    if showsFavorite {
                        FavoriteButton(isFavorite: model.isFavorite(kind: "track", id: String(track.id))) {
                            Task { await model.toggleFavorite(kind: "track", id: String(track.id)) }
                        }
                    }
                    if showsMenu {
                        TrackMenuButton(
                            track: track,
                            font: .subheadline,
                            onOpenAlbum: onOpenAlbum,
                            onOpenArtist: onOpenArtist,
                            onError: onError)
                    }
                }
            }
        }
        .frame(minHeight: 44)
        .contentShape(Rectangle())
        .onTapGesture { playAction?() }
    }
}

// MARK: - Группа строк (стиль List(.insetGrouped) для ScrollView-экранов, BUG-16)

/// Контейнер строк для ScrollView-экранов в стиле `List(.insetGrouped)`:
/// групповой фон, скругление 12, разделители между строками (последняя — без)
/// с отступом под текст (16 + обложка 44 + 8). Внешний отступ 16 задаёт экран;
/// строки — существующий `TrackRow`, без дублей разметки. Инсеты строк — как
/// у List(.insetGrouped) («Треки»): 16 по горизонтали и 11 по вертикали.
struct GroupedTrackList<Item: Identifiable, Row: View>: View {
    let items: [Item]
    private let row: (Item) -> Row

    init(_ items: [Item], @ViewBuilder row: @escaping (Item) -> Row) {
        self.items = items
        self.row = row
    }

    var body: some View {
        VStack(spacing: 0) {
            ForEach(items.indices, id: \.self) { index in
                row(items[index])
                    .padding(.horizontal, 16)
                    .padding(.vertical, 11)
                if index < items.count - 1 {
                    Divider()
                        .padding(.leading, 68)
                }
            }
        }
        .background(Color(.secondarySystemGroupedBackground))
        .clipShape(RoundedRectangle(cornerRadius: 12))
    }
}

// MARK: - Плитка и сетка альбомов

struct AlbumTile: View {
    let album: Album
    let artworkID: String?

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            // BUG-13 (уточнение владельца): квадрат — это РАМКА; обложка вписывается
            // в неё с сохранением пропорций (aspect-fit), поля letterbox без кропа.
            Color.clear
                .aspectRatio(1, contentMode: .fit)
                .frame(maxWidth: .infinity)
                .background(Color(.secondarySystemGroupedBackground))
                .overlay {
                    ArtworkView(
                        artworkID: artworkID,
                        placeholderIcon: "opticaldisc",
                        contentMode: .fit)
                }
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

// MARK: - Градиент-заглушка плейлиста (UIX-9-2)

/// Плейлист-заглушка: только системный accent-градиент + белая иконка.
struct PlaylistArtwork: View {
    var size: CGFloat = 56
    var cornerRadius: CGFloat = 12

    var body: some View {
        RoundedRectangle(cornerRadius: cornerRadius)
            .fill(
                LinearGradient(
                    colors: [
                        Color.accentColor.opacity(0.65),
                        Color.accentColor.opacity(0.25),
                    ],
                    startPoint: .topLeading,
                    endPoint: .bottomTrailing))
            .frame(width: size, height: size)
            .overlay {
                Image(systemName: "music.note.list")
                    .font(.title2)
                    .foregroundStyle(.white)
            }
    }
}

// MARK: - Тост (UIX-10-4)

/// Капсула с текстом: `.ultraThinMaterial`, `.footnote`, паддинги 12/8, радиус 12.
struct ToastView: View {
    let message: String

    var body: some View {
        Text(message)
            .font(.footnote)
            .padding(.horizontal, 12)
            .padding(.vertical, 8)
            .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 12))
            .clipShape(RoundedRectangle(cornerRadius: 12))
            .accessibilityLabel(message)
    }
}

// MARK: - Меню «⋮» трека (UIX-10-1)

/// Меню «⋮» трека: Информация, к альбому, к исполнителю, «Играть далее»,
/// «Добавить в плейлист»; «Дополнительно» скрыт до фазы PLUG.
/// Пункта «В избранное» нет (сердечко — отдельная кнопка).
struct TrackMenuButton: View {
    @Environment(AppModel.self) private var model
    let track: Track
    /// Шрифт иконки ⋮: в строках списков `.subheadline`, в полном плеере `.title2`
    /// (UIX-14-v2/UIX-5-5).
    var font: Font = .subheadline
    /// Пуш альбома; экран-владелец стека передаёт свой @State + navigationDestination.
    var onOpenAlbum: ((Album) -> Void)?
    /// Пуш артиста; экран-владелец стека передаёт свой @State + navigationDestination.
    var onOpenArtist: ((Artist) -> Void)?
    /// Локальный баннер экрана (UIX-13), например albumNotFound.
    var onError: ((String) -> Void)?

    @State private var showInfo = false
    @State private var showAddToPlaylist = false

    private var pluginItems: [PluginMenuItem] {
        model.trackMenuItems(for: track.id)
    }

    var body: some View {
        Menu {
            Button {
                showInfo = true
            } label: {
                Label(L10n.trackInfo, systemImage: "info.circle")
            }
            Button {
                openAlbum()
            } label: {
                Label(L10n.goToAlbum, systemImage: "opticaldisc")
            }
            Button {
                openArtist()
            } label: {
                Label(L10n.goToArtist, systemImage: "music.mic")
            }
            Button {
                playNext()
            } label: {
                Label(L10n.playNext, systemImage: "text.line.first.and.arrowtriangle.forward")
            }
            Button {
                showAddToPlaylist = true
            } label: {
                Label(L10n.addToPlaylist, systemImage: "text.badge.plus")
            }
            // «Дополнительно» (UIX-10-1 п.7, PLUG-5): подменю пунктов плагинов;
            // пока пунктов нет — пункт скрывается целиком.
            if !pluginItems.isEmpty {
                Divider()
                Menu {
                    ForEach(pluginItems) { item in
                        Button {
                            Task {
                                _ = await model.runPluginAction(
                                    pluginId: item.plugin,
                                    actionId: item.action.actionId,
                                    track: track)
                            }
                        } label: {
                            Label(item.title, systemImage: pluginSymbolName(item.symbol))
                        }
                    }
                } label: {
                    Label(L10n.more, systemImage: "ellipsis.circle")
                }
            }
        } label: {
            Image(systemName: "ellipsis")
                .font(font)
                .frame(minWidth: 44, minHeight: 44)
                .contentShape(Rectangle())
                .simultaneousGesture(TapGesture().onEnded {
                    // PLUG-9: меню трека подгружается при открытии.
                    Task { await model.loadTrackMenu(trackId: track.id) }
                })
        }
        .buttonStyle(.plain)
        .accessibilityLabel(L10n.more)
        .sheet(isPresented: $showInfo) {
            TrackInfoSheet(track: track)
        }
        .sheet(isPresented: $showAddToPlaylist) {
            AddToPlaylistSheet(track: track)
        }
    }

    private func openAlbum() {
        Task {
            if model.albumsState != .loaded {
                await model.loadAlbums()
            }
            if let album = model.albums.first(where: { $0.id == track.albumId }) {
                onOpenAlbum?(album)
            } else if let onError {
                onError(L10n.albumNotFound)
            } else {
                model.showToast(L10n.albumNotFound)
            }
        }
    }

    private func openArtist() {
        let artist = model.artists.first { $0.name == track.artist }
            ?? Artist(id: 0, name: track.artist)
        onOpenArtist?(artist)
    }

    private func playNext() {
        Task {
            if await model.playNext(track: track) {
                model.showToast(L10n.willPlayNext)
            }
        }
    }
}

/// Шит «Информация о треке» (UIX-10-1 п.1): medium, строки из Track.
private struct TrackInfoSheet: View {
    let track: Track

    var body: some View {
        NavigationStack {
            List {
                LabeledContent(L10n.trackTitle, value: track.title)
                LabeledContent(L10n.trackArtist, value: track.artist)
                LabeledContent(L10n.trackAlbum, value: track.album)
                LabeledContent(L10n.trackDuration, value: duration)
                LabeledContent(L10n.trackFormat, value: track.format)
            }
            .navigationTitle(L10n.trackInfo)
            .navigationBarTitleDisplayMode(.inline)
        }
        .presentationDetents([.medium])
    }

    /// Длительность m:ss (UIX-10-1).
    private var duration: String {
        String(format: "%d:%02d", track.duration / 60, track.duration % 60)
    }
}
