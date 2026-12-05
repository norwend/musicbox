import SwiftUI

/// Начальная настройка: адрес сервера и токен + проверка подключения.
/// Показывается онбордингом при первом запуске и из вкладки «Сервер».
struct ConnectionView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss

    @State private var baseURL = ""
    @State private var token = ""
    @State private var checking = false
    @State private var statusMessage: String?

    var body: some View {
        Form {
            Section("Адрес сервера") {
                TextField("http://192.168.1.10:18080", text: $baseURL)
                    .keyboardType(.URL)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
            }
            Section("Токен") {
                SecureField("musicbox-dev", text: $token)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
            }
            Section {
                Button(checking ? "Проверяем…" : "Сохранить и проверить") {
                    saveAndCheck()
                }
                .disabled(baseURL.isEmpty || token.isEmpty || checking)
            } footer: {
                if let statusMessage {
                    Text(statusMessage)
                }
            }
        }
        .navigationTitle("Подключение")
        .onAppear {
            baseURL = model.baseURL
            token = model.token
        }
    }

    private func saveAndCheck() {
        checking = true
        statusMessage = nil
        model.updateConnection(baseURL: baseURL, token: token)
        let client = model.client
        Task {
            do {
                _ = try await Task.detached { try await client.albums(sort: "title") }.value
                UserDefaults.standard.set(true, forKey: "serverSetupDone")
                dismiss()
            } catch {
                statusMessage = "Не удалось подключиться: \\(error.localizedDescription)"
            }
            checking = false
        }
    }
}
