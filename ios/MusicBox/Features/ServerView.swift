import SwiftUI

/// Вкладка «Настройки»: подключение, профиль, аддоны, добавление музыки, плейлисты,
/// квоты и паки (docs/ios.md §3, ui-and-shaders.md §2).
struct ServerView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        NavigationStack {
            List {
                Section(L10n.connectionSection) {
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

                // PLUG-6: секция «Расширения» — пункты плагинов из serverMenu.
                if !model.serverMenuItems.isEmpty {
                    Section(L10n.extensions) {
                        ForEach(model.serverMenuItems) { item in
                            Button {
                                Task {
                                    _ = await model.runPluginAction(
                                        pluginId: item.plugin,
                                        actionId: item.action.actionId)
                                }
                            } label: {
                                Label(item.title, systemImage: pluginSymbolName(item.symbol))
                            }
                        }
                    }
                }
            }
            .navigationTitle(L10n.settings)
            .task { await model.loadServerMenu() }
        }
    }
}
