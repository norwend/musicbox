import SwiftUI

/// Шит «Добавить в плейлист» (UIX-10-3): список плейлистов (градиент 44 + имя +
/// число треков), «Новый плейлист…», добавление трека (API-5) с тостом.
struct AddToPlaylistSheet: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss

    let track: Track

    @State private var showNewPlaylist = false
    @State private var adding = false

    var body: some View {
        NavigationStack {
            List {
                Button {
                    showNewPlaylist = true
                } label: {
                    Label(L10n.newPlaylist, systemImage: "plus.circle")
                }

                ForEach(model.playlists) { playlist in
                    Button {
                        add(to: playlist)
                    } label: {
                        HStack(spacing: 12) {
                            PlaylistArtwork(size: 44, cornerRadius: 6)
                            VStack(alignment: .leading, spacing: 2) {
                                Text(playlist.name)
                                    .font(.body)
                                    .lineLimit(1)
                                Text(L10n.tracksCount(playlist.trackCount))
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                            }
                            Spacer()
                        }
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                }

                if model.playlists.isEmpty && model.playlistsState == .loaded {
                    Text(L10n.noPlaylistsToAdd)
                        .foregroundStyle(.secondary)
                }
                if let message = model.playlistError {
                    Text(message)
                        .foregroundStyle(.red)
                }
            }
            .navigationTitle(L10n.addToPlaylist)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(L10n.cancel) { dismiss() }
                }
            }
            .task {
                model.clearPlaylistError()
                if model.playlistsState == .idle {
                    await model.loadPlaylists()
                }
            }
            .sheet(isPresented: $showNewPlaylist) {
                NewPlaylistSheet { playlist in
                    add(to: playlist)
                }
            }
        }
    }

    private func add(to playlist: Playlist) {
        guard !adding else { return }
        adding = true
        Task {
            let added = await model.playlistAddTrack(
                playlistID: playlist.id,
                trackID: String(track.id))
            adding = false
            guard added else { return }
            model.showToast(L10n.addedToPlaylist(playlist.name))
            dismiss()
        }
    }
}
