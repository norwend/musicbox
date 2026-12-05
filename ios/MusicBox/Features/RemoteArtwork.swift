import SwiftUI
import UIKit

/// Обложка альбома: отображение UIImage из локального пути, полученного через
/// `mbcoreArtworkFetch` (сеть + Bearer + дисковый кэш — в mbcore, U4).
/// В Swift нет ни URLSession, ни ручного Bearer-заголовка.
struct ArtworkView: View {
    @Environment(AppModel.self) private var model
    let artworkID: String?
    var placeholderIcon: String = "opticaldisc"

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
        do {
            let file = try await model.artworkFile(forArtworkID: artworkID)
            image = UIImage(contentsOfFile: file.path)
        } catch {
            image = nil
        }
    }
}
