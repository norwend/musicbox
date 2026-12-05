import SwiftUI

/// Начальная настройка: адрес сервера и токен + проверка подключения.
/// Показывается онбордингом при первом запуске и из вкладки «Настройки».
struct ConnectionView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss

    @State private var baseURL = ""
    @State private var token = ""
    @State private var checking = false
    @State private var statusMessage: String?
    @State private var statusIsError = false

    var body: some View {
        Form {
            Section(L10n.serverAddress) {
                TextField(L10n.serverAddressPlaceholder, text: $baseURL)
                    .keyboardType(.URL)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
            }
            Section(L10n.token) {
                SecureField(L10n.tokenPlaceholder, text: $token)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
            }
            Section {
                Button {
                    saveAndCheck()
                } label: {
                    HStack {
                        Text(checking ? L10n.checking : L10n.saveAndCheck)
                        Spacer()
                        if checking { ProgressView() }
                    }
                }
                .disabled(baseURL.isEmpty || token.isEmpty || checking)
            } footer: {
                if let statusMessage {
                    Text(statusMessage)
                        .foregroundStyle(statusIsError ? .red : .green)
                }
            }
        }
        .navigationTitle(L10n.connection)
        .onAppear {
            baseURL = model.baseURL
            token = model.token
        }
    }

    private func saveAndCheck() {
        let trimmedURL = baseURL.trimmingCharacters(in: .whitespacesAndNewlines)
        guard isValidServerURL(trimmedURL) else {
            statusIsError = true
            statusMessage = L10n.invalidURL
            return
        }
        checking = true
        statusMessage = nil
        Task {
            let ok = await model.connect(baseURL: trimmedURL, token: token)
            checking = false
            if ok {
                statusIsError = false
                statusMessage = L10n.saved
                dismiss()
            } else {
                statusIsError = true
                statusMessage = L10n.connectFailed
            }
        }
    }

    private func isValidServerURL(_ value: String) -> Bool {
        guard let components = URLComponents(string: value),
              let scheme = components.scheme?.lowercased(),
              scheme == "http" || scheme == "https",
              components.host != nil else {
            return false
        }
        return true
    }
}
