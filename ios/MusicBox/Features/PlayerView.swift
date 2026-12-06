import SwiftUI

/// Полноэкранный плеер (UIX-5): blur-фон, обложка r8, кастомный слайдер,
/// контролы двух рядов, шит очереди и синхронные тексты.
struct PlayerView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let track: Track
    /// Контекст очереди (например, треки альбома); из него строится up-next.
    var queue: [Track] = []

    @State private var errorMessage: String?
    @State private var showError = false
    @State private var showQueue = false
    @State private var showLyrics = false
    @State private var scrubTime: Double = 0
    @State private var isScrubbing = false
    @State private var pushedAlbum: Album?
    @State private var pushedArtist: Artist?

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
                        .font(.body)
                        .foregroundStyle(.secondary)
                }

                progressSection

                controls

                Spacer(minLength: 0)
            }
            .padding(.horizontal, 16)
            .padding(.top, 24)
        }
        .navigationTitle(track.album)
        .navigationBarTitleDisplayMode(.inline)
        .navigationDestination(item: $pushedAlbum) { AlbumView(album: $0) }
        .navigationDestination(item: $pushedArtist) { ArtistView(artist: $0) }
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
            if let artwork = model.player.artwork {
                Image(uiImage: artwork)
                    .resizable()
                    .scaledToFill()
                    .blur(radius: 60)
                    .scaleEffect(1.2)
                Color.black.opacity(0.35)
            }
        }
        .ignoresSafeArea()
    }

    /// UIX-5-2 (ревизия BUG-11): ограниченный квадрат — картинка рисуется ВНУТРИ
    /// рамки и не влияет на ширину лэйаута; высота подстраивается под доступное
    /// место (aspectRatio .fit), поэтому обложка не занимает весь экран.
    /// Ширина — как у обложки в View альбома (окно − 32: padding 16 × 2), r8 continuous.
    private var cover: some View {
        Color.clear
            .aspectRatio(1, contentMode: .fit)
            .frame(maxWidth: .infinity)
            .overlay {
                if let artwork = model.player.artwork {
                    Image(uiImage: artwork)
                        .resizable()
                        .scaledToFill()
                } else {
                    ArtworkView(artworkID: model.artworkID(forTrack: track))
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
            .gesture(
                DragGesture(minimumDistance: 60)
                    .onEnded { value in
                        if value.translation.height > 80 { dismiss() }
                    })
    }

    /// UIX-5-4: кастомный слайдер — зона 28, дорожка/прогресс 4, точка 12/16;
    /// ширина — ширина контента VStack (та же, что у обложки).
    private var progressSection: some View {
        VStack(spacing: 6) {
            GeometryReader { geo in
                let width = geo.size.width
                let fraction = CGFloat(min(max(displayedTime / sliderMax, 0), 1))
                // BUG-11: точка (16 при скраббинге / 12 иначе) не должна выходить
                // за дорожку — clamp с половинным диаметром.
                let pointInset: CGFloat = isScrubbing ? 8 : 6
                ZStack(alignment: .leading) {
                    Capsule()
                        .fill(.quaternary)
                        .frame(height: 4)
                    Capsule()
                        .fill(.tint)
                        .frame(width: width * fraction, height: 4)
                    Circle()
                        .fill(.white)
                        .frame(
                            width: isScrubbing ? 16 : 12,
                            height: isScrubbing ? 16 : 12)
                        .shadow(radius: 2)
                        .position(
                            x: min(max(width * fraction, pointInset), max(width - pointInset, pointInset)),
                            y: 14)
                        .animation(reduceMotion ? nil : .snappy, value: isScrubbing)
                }
                .frame(width: width, height: 28)
                .clipped()
                .contentShape(Rectangle())
                .gesture(
                    DragGesture(minimumDistance: 0)
                        .onChanged { value in
                            isScrubbing = true
                            scrubTime = time(at: value.location.x, width: width)
                        }
                        .onEnded { value in
                            scrubTime = time(at: value.location.x, width: width)
                            isScrubbing = false
                            model.player.seek(to: scrubTime)
                        })
                .accessibilityLabel(L10n.elapsedTime)
            }
            .frame(height: 28)

            HStack {
                Text(DurationFormat.string(Int(displayedTime)))
                    .font(.caption)
                    .monospacedDigit()
                    .foregroundStyle(.secondary)
                Spacer()
                Text(DurationFormat.string(Int(model.player.duration)))
                    .font(.caption)
                    .monospacedDigit()
                    .foregroundStyle(.secondary)
            }
        }
        .frame(maxWidth: .infinity)
    }

    /// UIX-5-5: главный ряд (spacing 56) и второй ряд (spacing 48).
    private var controls: some View {
        VStack(spacing: 24) {
            HStack(spacing: 56) {
                Button {
                    model.player.previousTrack()
                } label: {
                    Image(systemName: "backward.fill")
                        .font(.title)
                        .frame(minWidth: 44, minHeight: 44)
                }
                .buttonStyle(.plain)
                .accessibilityLabel(L10n.previous)

                Button {
                    model.player.toggle()
                } label: {
                    Image(systemName: model.player.isPlaying ? "pause.circle.fill" : "play.circle.fill")
                        .font(.system(size: playButtonSize))
                        .symbolRenderingMode(.hierarchical)
                        .frame(minWidth: 64, minHeight: 64)
                }
                .buttonStyle(.plain)
                .accessibilityLabel(model.player.isPlaying ? L10n.pause : L10n.play)

                Button {
                    model.player.nextTrack()
                } label: {
                    Image(systemName: "forward.fill")
                        .font(.title)
                        .frame(minWidth: 44, minHeight: 44)
                }
                .buttonStyle(.plain)
                .accessibilityLabel(L10n.next)
            }

            HStack(spacing: 48) {
                Button {
                    Task {
                        await model.toggleFavorite(
                            kind: "track",
                            id: String(track.id))
                    }
                } label: {
                    Image(systemName: favorite ? "heart.fill" : "heart")
                        .font(.title2)
                        .frame(minWidth: 44, minHeight: 44)
                }
                .buttonStyle(.plain)
                .accessibilityLabel(favorite ? L10n.removeFromFavorites : L10n.addToFavorites)

                Button {
                    showLyrics = true
                } label: {
                    Image(systemName: "text.bubble")
                        .font(.title2)
                        .frame(minWidth: 44, minHeight: 44)
                }
                .buttonStyle(.plain)
                .accessibilityLabel(L10n.lyrics)

                Button {
                    showQueue = true
                } label: {
                    Image(systemName: "list.bullet")
                        .font(.title2)
                        .frame(minWidth: 44, minHeight: 44)
                }
                .buttonStyle(.plain)
                .accessibilityLabel(L10n.queue)

                TrackMenuButton(
                    track: track,
                    font: .title2,
                    onOpenAlbum: { pushedAlbum = $0 },
                    onOpenArtist: { pushedArtist = $0 },
                    onError: nil)
            }
        }
    }

    private var favorite: Bool {
        model.isFavorite(kind: "track", id: String(track.id))
    }

    /// UIX-5-6: очередь с мини-обложками 42×42 (r6), метками и переходом к треку.
    private var queueSheet: some View {
        NavigationStack {
            List {
                Section(L10n.nowPlaying) {
                    if let current = model.player.currentTrack {
                        queueRow(current, systemImage: "music.note")
                    }
                }
                if !model.player.upNext.isEmpty {
                    Section(L10n.upNext) {
                        ForEach(model.player.upNext) { track in
                            queueRow(track, systemImage: "forward.fill")
                        }
                    }
                }
            }
            .navigationTitle(L10n.queue)
        }
    }

    private func queueRow(_ track: Track, systemImage: String) -> some View {
        Button {
            Task { await model.play(track: track, queue: queueForPlay) }
        } label: {
            HStack(spacing: 12) {
                ArtworkView(
                    artworkID: model.artworkID(forTrack: track),
                    placeholderIcon: "music.note")
                    .frame(width: 42, height: 42)
                    .clipShape(RoundedRectangle(cornerRadius: 6))
                Label("\(track.title) · \(track.artist)", systemImage: systemImage)
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }

    /// UIX-5-6: очередь для model.play — upNext + текущий трек.
    private var queueForPlay: [Track] {
        var tracks = model.player.upNext
        if let current = model.player.currentTrack {
            tracks.append(current)
        }
        return tracks
    }

    private var lyricsSheet: some View {
        NavigationStack {
            Group {
                if !model.player.syncedLines.isEmpty {
                    ScrollViewReader { proxy in
                        ScrollView {
                            LazyVStack(alignment: .leading, spacing: 10) {
                                ForEach(model.player.syncedLines) { line in
                                    Text(line.text)
                                        .font(.body)
                                        .fontWeight(isCurrent(line) ? .bold : .regular)
                                        .foregroundStyle(isCurrent(line) ? Color.primary : Color.secondary)
                                        .id(line.id)
                                }
                            }
                            .padding()
                        }
                        .onChange(of: model.player.currentSyncedLine()?.id) { _, newID in
                            if let newID {
                                withAnimation { proxy.scrollTo(newID, anchor: .center) }
                            }
                        }
                    }
                } else if let plain = model.player.lyrics?.plain, !plain.isEmpty {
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
        }
    }

    private var sliderMax: Double {
        max(model.player.duration, 1)
    }

    private var displayedTime: Double {
        isScrubbing ? scrubTime : model.player.currentTime
    }

    private func time(at x: CGFloat, width: CGFloat) -> Double {
        guard width > 0 else { return 0 }
        let fraction = min(max(x / width, 0), 1)
        return Double(fraction) * sliderMax
    }

    private func isCurrent(_ line: SyncedLine) -> Bool {
        model.player.currentSyncedLine()?.id == line.id
    }

    private func start() async {
        // Трек уже играет (например, вход с мини-бара) — не перезапускаем с нуля.
        guard model.player.currentTrack?.id != track.id else { return }
        do {
            let url = try await model.client.streamUrl(trackId: track.id)
            let fromTapped = Array(queue.drop(while: { $0.id != track.id }))
            let playQueue = fromTapped.isEmpty ? [track] : fromTapped
            await model.player.play(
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
