import SwiftUI

/// Вкладка «Настройки»: подключение, профиль, аддоны, добавление музыки, плейлисты,
/// квоты и паки (docs/ios.md §3, ui-and-shaders.md §2).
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

                Section(L10n.serverSection) {
                    NavigationLink {
                        QuotasView()
                    } label: {
                        Label(L10n.quotas, systemImage: "externaldrive")
                    }
                    NavigationLink {
                        PacksView()
                    } label: {
                        Label(L10n.packs, systemImage: "shippingbox")
                    }
                    // LOG-5: экран лога приложения (диагностика переподключений).
                    NavigationLink {
                        LogView()
                    } label: {
                        Label(L10n.logs, systemImage: "doc.text")
                    }
                }
            }
            .navigationTitle(L10n.settings)
        }
    }
}
