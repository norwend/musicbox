import SwiftUI
import UIKit

/// Экран «Профиль»: отображаемое имя владельца сервера и данные аккаунта/инстанса.
struct ProfileView: View {
    @Environment(AppModel.self) private var model

    @State private var displayName = ""
    @State private var saving = false
    @State private var saveMessage: String?
    @State private var saveSucceeded = false

    var body: some View {
        Form {
            Section {
                TextField(L10n.displayName, text: $displayName)
                    .textInputAutocapitalization(.words)
                    .autocorrectionDisabled()
                    .onChange(of: displayName) { _, newValue in
                        if newValue.count > 100 {
                            displayName = String(newValue.prefix(100))
                        }
                    }
                Button {
                    save()
                } label: {
                    HStack {
                        Text(saving ? L10n.saving : L10n.save)
                        Spacer()
                        if saving { ProgressView() }
                    }
                }
                .disabled(saving || trimmedName.isEmpty)
            } header: {
                Text(L10n.owner)
            } footer: {
                if let saveMessage {
                    Text(saveMessage)
                        .foregroundStyle(saveSucceeded ? .green : .red)
                } else if let message = model.profileState.errorMessage {
                    Text("\(L10n.profileLoadFailed) \(message)")
                }
            }

            Section(L10n.serverSection) {
                LabeledContent(L10n.account, value: model.profile?.actor ?? "—")
                LabeledContent(L10n.instance, value: model.profile?.instance ?? "—")
            }
        }
        .navigationTitle(L10n.profile)
        .overlay {
            if model.profileState == .loading && model.profile == nil {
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
            saveMessage = saveSucceeded ? L10n.saved : L10n.errorGeneric
            UIAccessibility.post(notification: .announcement, argument: saveMessage)
        }
    }
}
