import SwiftUI
import UIKit

/// Обложка альбома: загрузка с Bearer-авторизацией и UI-кэшем в памяти.
/// Дисковый кэш обложек — ответственность mbcore (docs/client-core.md §1);
/// здесь — только отображение и лёгкий презентационный кэш.
struct ArtworkView: View {
    let url: URL?
    let token: String
    var placeholderIcon: String = "opticaldisc"

    @State private var image: UIImage?

    private static let cache = NSCache<NSURL, UIImage>()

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
        .task(id: url) { await load() }
    }

    @MainActor
    private func load() async {
        guard let url else {
            image = nil
            return
        }
        if let cached = Self.cache.object(forKey: url as NSURL) {
            image = cached
            return
        }
        image = nil
        var request = URLRequest(url: url)
        request.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization")
        if let (data, _) = try? await URLSession.shared.data(for: request),
           let decoded = UIImage(data: data) {
            Self.cache.setObject(decoded, forKey: url as NSURL)
            image = decoded
        }
    }
}
