import SwiftUI

/// Экран «Аддоны»: провайдеры (плагины) сервера с переключателем вкл/выкл,
/// статусом/версией и конфиг-формой из `formSchema` (docs/audit/ui.md P1–P4, U22).
struct ProvidersView: View {
    @Environment(AppModel.self) private var model
    @State private var configProvider: Provider?

    var body: some View {
        List(model.providers) { provider in
            VStack(alignment: .leading, spacing: 8) {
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
                if provider.formSchema != nil {
                    Button {
                        configProvider = provider
                    } label: {
                        Label(L10n.config, systemImage: "slider.horizontal.3")
                            .font(.subheadline)
                    }
                    .buttonStyle(.borderless)
                }
            }
        }
        .navigationTitle(L10n.addons)
        .statusOverlay(
            StatusOverlay(
                state: model.providersState,
                isEmpty: model.providers.isEmpty,
                emptyTitle: L10n.noAddons,
                emptySystemImage: "puzzlepiece.extension",
                emptyDescription: Text(L10n.noAddonsDescription),
                retry: { Task { await model.loadProviders() } },
                bannerOnNonEmpty: true))
        .sheet(item: $configProvider) { provider in
            ProviderConfigSheet(provider: provider)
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

/// Статический JSON-редактор схемы конфигурации провайдера (formSchema).
struct ProviderConfigSheet: View {
    @Environment(\.dismiss) private var dismiss
    let provider: Provider

    var body: some View {
        NavigationStack {
            ScrollView {
                Text(prettyFormSchema)
                    .font(.system(.footnote, design: .monospaced))
                    .textSelection(.enabled)
                    .padding()
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
            .navigationTitle(provider.name)
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button(L10n.done) { dismiss() }
                }
            }
        }
    }

    private var prettyFormSchema: String {
        guard let raw = provider.formSchema,
              let data = raw.data(using: .utf8),
              let object = try? JSONSerialization.jsonObject(with: data),
              let pretty = try? JSONSerialization.data(
                withJSONObject: object, options: [.prettyPrinted, .sortedKeys]),
              let string = String(data: pretty, encoding: .utf8) else {
            return provider.formSchema ?? ""
        }
        return string
    }
}
