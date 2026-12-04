import AVFoundation
import SwiftUI

struct PlayerView: View {
    @Environment(AppModel.self) private var model
    let track: Track

    @State private var player: AVPlayer?
    @State private var isPlaying = false
    @State private var errorMessage: String?

    var body: some View {
        VStack(spacing: 28) {
            Spacer()
            RoundedRectangle(cornerRadius: 28)
                .fill(.quaternary)
                .aspectRatio(1, contentMode: .fit)
                .overlay {
                    Image(systemName: "waveform")
                        .font(.system(size: 64))
                        .foregroundStyle(.secondary)
                }
                .padding(.horizontal, 24)

            VStack(spacing: 6) {
                Text(track.title).font(.title2.bold())
                Text(track.artist).foregroundStyle(.secondary)
            }

            Button {
                if isPlaying { player?.pause() } else { player?.play() }
                isPlaying.toggle()
            } label: {
                Image(systemName: isPlaying ? "pause.circle.fill" : "play.circle.fill")
                    .font(.system(size: 64))
                    .symbolRenderingMode(.hierarchical)
            }
            .buttonStyle(.plain)

            Spacer()
        }
        .navigationTitle(track.album)
        .navigationBarTitleDisplayMode(.inline)
        .onAppear(perform: start)
        .onDisappear {
            player?.pause()
            player = nil
            isPlaying = false
        }
        .alert("Ошибка воспроизведения", isPresented: .constant(errorMessage != nil)) {
            Button("OK") { errorMessage = nil }
        } message: {
            Text(errorMessage ?? "")
        }
    }

    private func start() {
        do {
            let url = try model.client.streamUrl(trackId: track.id)
            // На iOS константа AVURLAssetHTTPHeaderFieldsKey не экспортируется в Swift —
            // ключ передаётся строкой (работает в AVFoundation на iOS 7+).
            let options: [String: Any] = [
                "AVURLAssetHTTPHeaderFieldsKey": ["Authorization": "Bearer \(model.token)"]
            ]
            let asset = AVURLAsset(url: url, options: options)
            let item = AVPlayerItem(asset: asset)
            item.preferredForwardBufferDuration = 15  // ~15 с впереди — сглаживает недобор сети
            let avPlayer = AVPlayer(playerItem: item)
            avPlayer.automaticallyWaitsToMinimizeStalling = true
            player = avPlayer
            avPlayer.play()
            isPlaying = true
        } catch {
            errorMessage = error.localizedDescription
        }
    }
}
