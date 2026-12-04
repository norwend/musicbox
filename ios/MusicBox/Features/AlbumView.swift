import SwiftUI

struct AlbumView: View {
    @Environment(AppModel.self) private var model
    let album: Album

    @State private var detail: AlbumDetail?
    @State private var errorMessage: String?

    var body: some View {
        List {
            if let coverURL = model.artworkURL(for: detail?.coverUrl) {
                Section {
                    AsyncImage(url: coverURL) { image in
                        image.resizable().scaledToFit()
                    } placeholder: {
                        ProgressView()
                    }
                    .frame(maxWidth: .infinity)
                    .clipShape(RoundedRectangle(cornerRadius: 16))
                    .listRowInsets(EdgeInsets())
                    .listRowBackground(Color.clear)
                }
            }
            if let detail {
                Section {
                    ForEach(detail.tracks) { track in
                        NavigationLink {
                            PlayerView(track: track)
                        } label: {
                            HStack(spacing: 12) {
                                Text(String(format: "%02d", track.trackNo))
                                    .monospacedDigit()
                                    .foregroundStyle(.secondary)
                                Text(track.title)
                                Spacer()
                                Text(timeString(track.duration))
                                    .monospacedDigit()
                                    .foregroundStyle(.secondary)
                            }
                        }
                    }
                } header: {
                    Text("\(detail.artist) · \(detail.year) · \(detail.trackCount) треков")
                }
            }
        }
        .navigationTitle(album.title)
        .task { await load() }
        .overlay {
            if detail == nil && errorMessage == nil { ProgressView() }
        }
        .alert("Ошибка", isPresented: .constant(errorMessage != nil)) {
            Button("OK") { errorMessage = nil }
        } message: {
            Text(errorMessage ?? "")
        }
    }

    private func load() async {
        let client = model.client
        do {
            detail = try await Task.detached { try client.album(id: album.id) }.value
        } catch {
            errorMessage = error.localizedDescription
        }
    }

    private func timeString(_ seconds: Int) -> String {
        String(format: "%d:%02d", seconds / 60, seconds % 60)
    }
}
