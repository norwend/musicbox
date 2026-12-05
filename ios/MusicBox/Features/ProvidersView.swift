import SwiftUI

/// Экран «Аддоны»: провайдеры (плагины) сервера с переключателем вкл/выкл,
/// статусом/версией и откатом тумблера при ошибке (docs/audit/ui.md P1–P4).
struct ProvidersView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List(model.providers) { provider in
            VStack(alignment: .leading, spacing: 6) {
                HStack(spacing: 12) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(provider.name)
                        Text(provider.id)
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                    Spacer()
                    Toggle(provider.name, isOn: binding(for: provider.id))
                        .labelsHidden()
                        .accessibilityLabel(provider.name)
                        .accessibilityValue(provider.enabled ? L10n.enabled : L10n.disabled)
                }
                Text(subtitle(for: provider))
                    .font(.caption2)
                    .foregroundStyle(.secondary)
            }
        }
        .navigationTitle(L10n.addons)
        .overlay {
            StatusOverlay(
                state: model.providersState,
                isEmpty: model.providers.isEmpty,
                emptyTitle: L10n.noAddons,
                emptySystemImage: "puzzlepiece.extension",
                emptyDescription: Text(L10n.noAddonsDescription))
        }
        .task { await model.loadProviders() }
        .refreshable { await model.loadProviders() }
    }

    /// Binding читает текущее значение из модели (не из замыкания ForEach),
    /// а при неудаче серверного вызова тумблер сам откатывается.
    private func binding(for id: String) -> Binding<Bool> {
        Binding(
            get: { model.providers.first(where: { $0.id == id })?.enabled ?? false },
            set: { newValue in
                Task { await model.setProviderEnabled(id: id, enabled: newValue) }
            })
    }

    private func subtitle(for provider: Provider) -> String {
        var parts: [String] = []
        if let version = provider.version, !version.isEmpty {
            parts.append(version)
        }
        parts.append(provider.status)
        if !provider.capabilities.isEmpty {
            parts.append(provider.capabilities.joined(separator: ", "))
        }
        return parts.joined(separator: " · ")
    }
}
