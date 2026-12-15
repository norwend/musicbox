import SwiftUI
import UIKit

/// Обложка альбома: отображение UIImage из локального пути, полученного через
/// `mbcoreArtworkFetch` (сеть + Bearer + дисковый кэш — в mbcore, U4).
/// В Swift нет ни URLSession, ни ручного Bearer-заголовка.
struct ArtworkView: View {
    @Environment(AppModel.self) private var model
    let artworkID: String?
    var placeholderIcon: String = "opticaldisc"
    /// BUG-13: способ вписывания картинки в рамку. `.fill` (по умолчанию) — как во
    /// всех существующих местах (кроп по рамке); `.fit` — с сохранением пропорций
    /// и letterbox (квадратная рамка AlbumTile).
    var contentMode: ContentMode = .fill

    @State private var image: UIImage?

    var body: some View {
        Group {
            if let image {
                Image(uiImage: image)
                    .resizable()
                    .aspectRatio(contentMode: contentMode)
            } else {
                Rectangle()
                    .fill(.quaternary)
                    .overlay {
                        Image(systemName: placeholderIcon)
                            .foregroundStyle(.secondary)
                    }
            }
        }
        .task(id: artworkID) { await load() }
    }

    @MainActor
    private func load() async {
        guard let artworkID else {
            image = nil
            return
        }
        image = await loadArtworkImage(artworkID: artworkID, model: model)
    }
}

/// BUG-11 follow-up 5: квадратная область обложки полного плеера (ширину окно−32
/// задаёт VStack с padding 16). Картинка вписывается aspect-fit (без кропа), поля
/// letterbox непрозрачны (цвет фона, по умолчанию systemGroupedBackground), а
/// r8 continuous применяется к самому artwork, а не к квадратному контейнеру.
struct SquareArtworkView: View {
    @Environment(AppModel.self) private var model
    let artworkID: String?
    /// Готовая картинка (например, из PlayerState.artwork); если нет — грузим по artworkID.
    var image: UIImage? = nil
    /// Непрозрачный фон полей вписывания; по умолчанию совпадает с фоном плеера.
    var letterboxColor: Color = Color(.systemGroupedBackground)
    var cornerRadius: CGFloat = 8

    @State private var loadedImage: UIImage?

    private var displayedImage: UIImage? { image ?? loadedImage }

    var body: some View {
        GeometryReader { geo in
            let side = max(min(geo.size.width, geo.size.height), 1)
            ZStack {
                letterboxColor
                if let displayedImage {
                    artwork(displayedImage, side: side)
                } else {
                    Image(systemName: "opticaldisc")
                        .font(.system(size: max(side * 0.18, 20)))
                        .foregroundStyle(.secondary)
                }
            }
            .frame(width: side, height: side)
        }
        .aspectRatio(1, contentMode: .fit)
        .task(id: artworkID) { await load() }
    }

    /// Artwork вписывается в квадрат с сохранением пропорций; clip r8 — на самой
    /// картинке (её видимом прямоугольнике), а не на квадрате-контейнере.
    private func artwork(_ image: UIImage, side: CGFloat) -> some View {
        let ratio = image.size.width / max(image.size.height, 1)
        let fitted = ratio >= 1
            ? CGSize(width: side, height: side / ratio)
            : CGSize(width: side * ratio, height: side)
        return Image(uiImage: image)
            .resizable()
            .interpolation(.high)
            .frame(width: fitted.width, height: fitted.height)
            .clipShape(RoundedRectangle(cornerRadius: cornerRadius, style: .continuous))
    }

    @MainActor
    private func load() async {
        if image != nil {
            loadedImage = nil
            return
        }
        guard let artworkID else {
            loadedImage = nil
            return
        }
        loadedImage = await loadArtworkImage(artworkID: artworkID, model: model)
    }
}

/// BUG-22: обложка не должна «теряться» из-за транзиентного сбоя сети — 1 попытка
/// и 4 повтора с паузами 2/5/15/30 c; успех прекращает попытки (заглушка — после).
/// ASYNC-2: вызов идёт через единственный конкурентный client, UI не блокируется.
@MainActor
private func loadArtworkImage(artworkID: String, model: AppModel) async -> UIImage? {
    var lastError: Error?
    let delays: [Int] = [2, 5, 15, 30]  // паузы после неудачных попыток (BUG-22)
    for attempt in 1...(delays.count + 1) {
        do {
            let file = try await model.artworkFile(forArtworkID: artworkID)
            if let image = UIImage(contentsOfFile: file.path) {
                return image
            }
            print("[artwork] failed to decode \(file.path) (artworkID=\(artworkID))")
        } catch {
            lastError = error
            print("[artwork] fetch failed for artworkID=\(artworkID) " +
                  "(attempt \(attempt)/\(delays.count + 1)): \(error)")
        }
        if Task.isCancelled { return nil }
        if attempt > delays.count { break }
        try? await Task.sleep(for: .seconds(delays[attempt - 1]))
        if Task.isCancelled { return nil }
    }
    // LOG-4: в лог приложения — только после исчерпания всех ретраев.
    if let lastError {
        model.log.append("artwork", "fetch failed id=\(artworkID) \(lastError)")
    }
    return nil
}

/// PLUG-4-1: обложка карточки ленты по абсолютному URL (artwork_url). Сеть и
/// дисковый кэш (artworkCacheDir, имя — хэш URL) — в AppModel.remoteArtworkImage.
struct RemoteArtworkView: View {
    @Environment(AppModel.self) private var model
    let urlString: String

    @State private var image: UIImage?

    var body: some View {
        Group {
            if let image {
                Image(uiImage: image)
                    .resizable()
                    .aspectRatio(contentMode: .fill)
            } else {
                Rectangle()
                    .fill(.quaternary)
                    .overlay {
                        Image(systemName: "music.note")
                            .foregroundStyle(.secondary)
                    }
            }
        }
        .task(id: urlString) {
            image = await model.remoteArtworkImage(urlString: urlString)
        }
    }
}
