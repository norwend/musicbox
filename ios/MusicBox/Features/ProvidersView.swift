import SwiftUI

/// Экран «Аддоны»: провайдеры (плагины) сервера с переключателем вкл/выкл.
struct ProvidersView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List(model.providers) { provider in
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(provider.name)
                    Text(provider.id)
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                Spacer()
                Toggle("", isOn: enabledBinding(for: provider))
                    .labelsHidden()
            }
        }
        .navigationTitle("Аддоны")
        .task { await model.loadProviders() }
        .refreshable { await model.loadProviders() }
    }

    private func enabledBinding(for provider: Provider) -> Binding<Bool> {
        Binding(
            get: { provider.enabled },
            set: { newValue in
                Task { await model.setProviderEnabled(id: provider.id, enabled: newValue) }
            })
    }
}
