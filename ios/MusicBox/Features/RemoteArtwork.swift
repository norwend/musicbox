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
        // BUG-9: обложка не должна «теряться» из-за транзиентного сбоя сети —
        // до 3 попыток с паузой 2 с; успех прекращает попытки (заглушка — после).
        for attempt in 1...3 {
            do {
                let file = try await model.artworkFile(forArtworkID: artworkID)
                image = UIImage(contentsOfFile: file.path)
                if image != nil { return }
                print("[artwork] failed to decode \(file.path) (artworkID=\(artworkID))")
            } catch {
                image = nil
                print("[artwork] fetch failed for artworkID=\(artworkID) (attempt \(attempt)/3): \(error)")
            }
            try? await Task.sleep(for: .seconds(2))
            if Task.isCancelled { return }
        }
    }
}
