import SwiftUI

/// Экран входа владельца (UIX-12, AUTH-7): сервер + логин/пароль, без поля токена.
/// Показывается fullScreenCover на первом запуске и после 401 (requireLogin).
struct LoginView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss

    @State private var baseURL = ""
    @State private var username = ""
    @State private var password = ""
    @State private var checking = false
    @State private var errorMessage: String?

    var body: some View {
        Form {
            Section(L10n.serverSection) {
                TextField(L10n.serverAddress, text: $baseURL)
                    .keyboardType(.URL)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
            }
            Section(L10n.accountSection) {
                TextField(L10n.username, text: $username)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                SecureField(L10n.password, text: $password)
            }
            Section {
                Button {
                    submit()
                } label: {
                    HStack {
                        Text(checking ? L10n.loggingIn : L10n.login)
                        Spacer()
                        if checking { ProgressView() }
                    }
                }
                .disabled(!canSubmit)
            } footer: {
                if let errorMessage {
                    Text(errorMessage)
                        .foregroundStyle(.red)
                }
            }
        }
        .navigationTitle(L10n.login)
        .onAppear {
            baseURL = model.baseURL
            errorMessage = model.requireLogin ? L10n.sessionExpired : nil
        }
        .onChange(of: username) { _, _ in clearError() }
        .onChange(of: password) { _, _ in clearError() }
    }

    private func clearError() {
        errorMessage = nil
        model.clearLoginError()
    }

    /// AUTH-7/UIX-12: кнопка disabled, если любое поле пусто (после trim) или идёт запрос.
    private var canSubmit: Bool {
        !checking
            && !baseURL.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
            && !username.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
            && !password.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    private func submit() {
        let trimmedURL = baseURL.trimmingCharacters(in: .whitespacesAndNewlines)
        guard isValidServerURL(trimmedURL) else {
            errorMessage = L10n.invalidURL
            return
        }
        checking = true
        errorMessage = nil
        let name = username
        let secret = password
        Task {
            let ok = await model.login(baseURL: trimmedURL, username: name, password: secret)
            checking = false
            if ok {
                dismiss()
            } else {
                errorMessage = model.loginError ?? L10n.errorGeneric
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
