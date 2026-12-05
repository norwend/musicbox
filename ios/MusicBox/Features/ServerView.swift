import SwiftUI

/// Вкладка «Настройки»: подключение, профиль, аддоны, добавление музыки, плейлисты.
/// Заглушки-«hammer» убраны: секции ведут на рабочие экраны (docs/audit/ui.md S1/S2).
struct ServerView: View {
    var body: some View {
        NavigationStack {
            List {
                Section(L10n.connectionSection) {
                    NavigationLink {
                        ConnectionView()
                    } label: {
                        Label(L10n.connectToServer, systemImage: "network")
                    }
                    NavigationLink {
                        ProfileView()
                    } label: {
                        Label(L10n.profile, systemImage: "person.crop.circle")
                    }
                }

                Section(L10n.library) {
                    NavigationLink {
                        ProvidersView()
                    } label: {
                        Label(L10n.addons, systemImage: "puzzlepiece.extension")
                    }
                    NavigationLink {
                        ImportView()
                    } label: {
                        Label(L10n.addMusic, systemImage: "square.and.arrow.down")
                    }
                    NavigationLink {
                        PlaylistsView()
                    } label: {
                        Label(L10n.playlists, systemImage: "list.bullet")
                    }
                }
            }
            .navigationTitle(L10n.settings)
        }
    }
}
