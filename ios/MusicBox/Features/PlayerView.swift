import SwiftUI

struct PlayerView: View {
    @Environment(AppModel.self) private var model
    @Environment(PlayerState.self) private var playerState
    let track: Track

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
                playerState.toggle()
            } label: {
                Image(systemName: playerState.isPlaying ? "pause.circle.fill" : "play.circle.fill")
                    .font(.system(size: 64))
                    .symbolRenderingMode(.hierarchical)
            }
            .buttonStyle(.plain)

            Spacer()
        }
        .navigationTitle(track.album)
        .navigationBarTitleDisplayMode(.inline)
        .onAppear(perform: start)
        // Намеренно без onDisappear-остановки: воспроизведение живёт в PlayerState
        // и продолжается в фоне / под мини-баром.
        .alert("Ошибка воспроизведения", isPresented: .constant(errorMessage != nil)) {
            Button("OK") { errorMessage = nil }
        } message: {
            Text(errorMessage ?? "")
        }
    }

    private func start() {
        // Трек уже играет (например, вход с мини-бара) — не перезапускаем с нуля.
        guard playerState.currentTrack?.id != track.id else { return }
        do {
            let url = try model.client.streamUrl(trackId: track.id)
            playerState.play(track: track, streamUrl: url, token: model.token)
        } catch {
            errorMessage = error.localizedDescription
        }
    }
}
