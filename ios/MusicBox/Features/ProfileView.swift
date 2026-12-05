import SwiftUI

/// Экран «Профиль»: отображаемое имя владельца сервера и данные актора/инстанса.
/// Имя сохраняется через mbcoreProfileSet, остальные поля — только для чтения.
struct ProfileView: View {
    @Environment(AppModel.self) private var model

    @State private var displayName = ""
    @State private var saving = false
    @State private var saveMessage: String?
    @State private var saveSucceeded = false

    var body: some View {
        Form {
            Section {
                TextField("Отображаемое имя", text: $displayName)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                Button {
                    save()
                } label: {
                    HStack {
                        Text(saving ? "Сохраняем…" : "Сохранить")
                        Spacer()
                        if saving { ProgressView() }
                    }
                }
                .disabled(saving || trimmedName.isEmpty)
            } header: {
                Text("Владелец")
            } footer: {
                if let saveMessage {
                    Text(saveMessage)
                        .foregroundStyle(saveSucceeded ? .green : .red)
                } else if model.profile == nil, let errorMessage = model.errorMessage {
                    Text("Не удалось загрузить профиль: \(errorMessage)")
                }
            }
            Section("Сервер") {
                LabeledContent("actor", value: model.profile?.actor ?? "—")
                LabeledContent("instance", value: model.profile?.instance ?? "—")
            }
        }
        .navigationTitle("Профиль")
        .overlay {
            if model.isLoading && model.profile == nil {
                ProgressView()
            }
        }
        .task {
            await model.loadProfile()
            displayName = model.profile?.displayName ?? ""
        }
    }

    private var trimmedName: String {
        displayName.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    private func save() {
        let name = trimmedName
        saving = true
        saveMessage = nil
        Task {
            saveSucceeded = await model.saveProfile(displayName: name)
            saving = false
            saveMessage = saveSucceeded
                ? "Сохранено"
                : (model.errorMessage ?? "Не удалось сохранить изменения")
        }
    }
}
