import SwiftUI

/// Полноэкранный плеер: обложка, blur-фон-расширение, слайдер прогресса,
/// управление, очередь-шит и синхронные тексты (docs/ios.md §3, ui-and-shaders.md §2).
struct PlayerView: View {
    @Environment(AppModel.self) private var model
    @Environment(PlayerState.self) private var playerState
    let track: Track
    /// Контекст очереди (например, треки альбома); из него строится up-next.
    var queue: [Track] = []

    @State private var errorMessage: String?
    @State private var showError = false
    @State private var showQueue = false
    @State private var showLyrics = false
    @State private var scrubTime: Double = 0
    @State private var isScrubbing = false

    @ScaledMetric(relativeTo: .largeTitle) private var playButtonSize: CGFloat = 64

    var body: some View {
        ZStack {
            background

            VStack(spacing: 24) {
                Spacer(minLength: 0)

                cover

                VStack(spacing: 6) {
                    Text(track.title)
                        .font(.title2.bold())
                        .multilineTextAlignment(.center)
                    Text(track.artist)
                        .foregroundStyle(.secondary)
                }

                progressSection

                controls

                Spacer(minLength: 0)
            }
            .padding(.horizontal, 24)
            .padding(.top, 24)
        }
        .navigationTitle(track.album)
        .navigationBarTitleDisplayMode(.inline)
        .task { await start() }
        .sheet(isPresented: $showQueue) {
            queueSheet.presentationDetents([.medium, .large])
        }
        .sheet(isPresented: $showLyrics) {
            lyricsSheet.presentationDetents([.medium, .large])
        }
        .alert(L10n.playbackError, isPresented: $showError) {
            Button(L10n.ok, role: .cancel) {}
        } message: {
            Text(errorMessage ?? "")
        }
    }

    private var background: some View {
        ZStack {
            Color(.systemBackground)
            if let artwork = playerState.artwork {
                Image(uiImage: artwork)
                    .resizable()
                    .scaledToFill()
                    .blur(radius: 60)
                    .scaleEffect(1.2)
                Color.black.opacity(0.35)  // затемнение по спецификации «blur + затемнение»
            }
        }
        .ignoresSafeArea()
    }

    private var cover: some View {
        Group {
            if let artwork = playerState.artwork {
                Image(uiImage: artwork)
                    .resizable()
                    .scaledToFill()
            } else {
                ArtworkView(artworkID: model.artworkID(forTrack: track))
            }
        }
        .frame(maxWidth: .infinity)
        .aspectRatio(1, contentMode: .fit)
        .clipShape(RoundedRectangle(cornerRadius: 24))
    }

    private var progressSection: some View {
        VStack(spacing: 6) {
            Slider(value: sliderValue, in: 0...sliderMax) { editing in
                isScrubbing = editing
                if !editing {
                    playerState.seek(to: scrubTime)
                }
            }
            .accessibilityLabel(L10n.elapsedTime)
            HStack {
                Text(DurationFormat.string(Int(displayedTime)))
                    .monospacedDigit()
                    .font(.caption)
                    .foregroundStyle(.secondary)
                Spacer()
                Text(DurationFormat.string(Int(playerState.duration)))
                    .monospacedDigit()
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
        }
    }

    private var controls: some View {
        HStack(spacing: 48) {
            Button {
                playerState.toggle()
            } label: {
                Image(systemName: playerState.isPlaying ? "pause.circle.fill" : "play.circle.fill")
                    .font(.system(size: playButtonSize))
                    .symbolRenderingMode(.hierarchical)
            }
            .buttonStyle(.plain)
            .accessibilityLabel(playerState.isPlaying ? L10n.pause : L10n.play)
            .frame(minWidth: 44, minHeight: 44)

            Button {
                showLyrics = true
            } label: {
                Image(systemName: "text.bubble")
                    .font(.title2)
            }
            .buttonStyle(.plain)
            .accessibilityLabel(L10n.lyrics)
            .frame(minWidth: 44, minHeight: 44)

            Button {
                showQueue = true
            } label: {
                Image(systemName: "list.bullet")
                    .font(.title2)
            }
            .buttonStyle(.plain)
            .accessibilityLabel(L10n.queue)
            .frame(minWidth: 44, minHeight: 44)
        }
    }

    private var queueSheet: some View {
        NavigationStack {
            List {
                Section(L10n.nowPlaying) {
                    if let current = playerState.currentTrack {
                        Label("\(current.title) · \(current.artist)", systemImage: "music.note")
                    }
                }
                if !playerState.upNext.isEmpty {
                    Section(L10n.upNext) {
                        ForEach(playerState.upNext) { track in
                            Label("\(track.title) · \(track.artist)", systemImage: "forward.fill")
                        }
                    }
                }
            }
            .navigationTitle(L10n.queue)
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button(L10n.done) { showQueue = false }
                }
            }
        }
    }

    private var lyricsSheet: some View {
        NavigationStack {
            Group {
                if !playerState.syncedLines.isEmpty {
                    ScrollViewReader { proxy in
                        ScrollView {
                            LazyVStack(alignment: .leading, spacing: 10) {
                                ForEach(playerState.syncedLines) { line in
                                    Text(line.text)
                                        .font(.body)
                                        .fontWeight(isCurrent(line) ? .bold : .regular)
                                        .foregroundStyle(isCurrent(line) ? Color.primary : Color.secondary)
                                        .id(line.id)
                                }
                            }
                            .padding()
                        }
                        .onChange(of: playerState.currentSyncedLine()?.id) { _, newID in
                            if let newID {
                                withAnimation { proxy.scrollTo(newID, anchor: .center) }
                            }
                        }
                    }
                } else if let plain = playerState.lyrics?.plain, !plain.isEmpty {
                    ScrollView {
                        Text(plain)
                            .font(.body)
                            .padding()
                    }
                } else {
                    ContentUnavailableView(L10n.noLyrics, systemImage: "text.bubble")
                }
            }
            .navigationTitle(L10n.lyrics)
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button(L10n.done) { showLyrics = false }
                }
            }
        }
    }

    private var sliderMax: Double {
        max(playerState.duration, 1)
    }

    private var displayedTime: Double {
        isScrubbing ? scrubTime : playerState.currentTime
    }

    private var sliderValue: Binding<Double> {
        Binding(
            get: { displayedTime },
            set: { scrubTime = $0 })
    }

    private func isCurrent(_ line: SyncedLine) -> Bool {
        playerState.currentSyncedLine()?.id == line.id
    }

    private func start() async {
        // Трек уже играет (например, вход с мини-бара) — не перезапускаем с нуля.
        guard playerState.currentTrack?.id != track.id else { return }
        do {
            let url = try await model.client.streamUrl(trackId: track.id)
            let fromTapped = Array(queue.drop(while: { $0.id != track.id }))
            let playQueue = fromTapped.isEmpty ? [track] : fromTapped
            await playerState.play(
                track: track,
                streamUrl: url,
                token: model.token,
                artworkID: model.artworkID(forTrack: track),
                client: model.client,
                artworkCacheDir: model.artworkCacheDir,
                queue: playQueue)
        } catch {
            errorMessage = L10n.message(for: error)
            showError = true
        }
    }
}
