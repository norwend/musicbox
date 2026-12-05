import SwiftUI

/// Шит создания плейлиста (UIX-9-4): Название/Описание, Отмена/Создать.
/// Успех — тост «Плейлист создан» и созданный Playlist в `onCreated`
/// (AddToPlaylistSheet добавляет в него трек — UIX-10-3).
struct NewPlaylistSheet: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss

    var onCreated: ((Playlist) -> Void)?

    @State private var name = ""
    @State private var description = ""
    @State private var creating = false

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    TextField(L10n.playlistName, text: $name)
                        .textInputAutocapitalization(.sentences)
                    TextField(L10n.playlistDescription, text: $description)
                }
                if let message = model.playlistError {
                    Text(message)
                        .foregroundStyle(.red)
                }
            }
            .navigationTitle(L10n.newPlaylist)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(L10n.cancel) { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button(creating ? L10n.saving : L10n.playlistCreate) { create() }
                        .disabled(creating || trimmedName.isEmpty)
                }
            }
        }
        .presentationDetents([.medium])
        .onAppear { model.clearPlaylistError() }
    }

    private var trimmedName: String {
        name.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    private func create() {
        let title = trimmedName
        guard !title.isEmpty else { return }
        creating = true
        Task {
            let playlist = await model.playlistCreate(
                name: title,
                description: description.trimmingCharacters(in: .whitespacesAndNewlines))
            creating = false
            guard let playlist else { return }
            model.showToast(L10n.playlistCreated)
            onCreated?(playlist)
            dismiss()
        }
    }
}
