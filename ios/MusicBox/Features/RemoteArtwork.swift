import SwiftUI

/// Обложка с Bearer-заголовком: обычный AsyncImage не шлёт токен (401).
struct RemoteArtwork: View {
    let url: URL?
    let token: String
    var size: CGFloat = 48
    var cornerRadius: CGFloat = 8

    @State private var image: UIImage?

    var body: some View {
        Group {
            if let image {
                Image(uiImage: image)
                    .resizable()
                    .scaledToFill()
            } else {
                RoundedRectangle(cornerRadius: cornerRadius)
                    .fill(.quaternary)
                    .overlay(Image(systemName: "opticaldisc").foregroundStyle(.secondary))
            }
        }
        .frame(width: size, height: size)
        .clipShape(RoundedRectangle(cornerRadius: cornerRadius))
        .task(id: url) { await load() }
    }

    private func load() async {
        guard let url else { return }
        image = nil
        var request = URLRequest(url: url)
        request.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization")
        if let (data, _) = try? await URLSession.shared.data(for: request) {
            image = UIImage(data: data)
        }
    }
}
