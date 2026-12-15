import SwiftUI
import UIKit

/// Экран «Профиль» (UIX-11-2): аватар с инициалами, отображаемое имя (шит
/// редактирования), тема оформления, безопасность (смена пароля) и выход.
struct ProfileView: View {
    @Environment(AppModel.self) private var model

    @State private var showNameEditor = false
    @State private var showPasswordSheet = false
    @State private var nameDraft = ""
    @State private var saving = false
    @State private var saveMessage: String?
    @State private var saveSucceeded = false

    var body: some View {
        @Bindable var bindableModel = model

        Form {
            Section {
                VStack(spacing: 12) {
                    avatar
                    Button {
                        nameDraft = model.profile?.displayName ?? ""
                        saveMessage = nil
                        showNameEditor = true
                    } label: {
                        Text(displayName)
                            .font(.title2.bold())
                            .foregroundStyle(.primary)
                            .multilineTextAlignment(.center)
                            .frame(maxWidth: .infinity, minHeight: 44)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(L10n.displayName)
                }
                .frame(maxWidth: .infinity)
                .padding(.vertical, 8)
                .listRowBackground(Color.clear)
            } footer: {
                if let message = model.profileState.errorMessage {
                    Text("\(L10n.profileLoadFailed) \(message)")
                }
            }

            Section(L10n.appearance) {
                Picker(L10n.appearance, selection: $bindableModel.appearance) {
                    ForEach(AppearanceMode.allCases) { mode in
                        Text(mode.title).tag(mode)
                    }
                }
                .pickerStyle(.segmented)
            }

            Section(L10n.serverSection) {
                LabeledContent(L10n.account, value: model.profile?.actor ?? "—")
                LabeledContent(L10n.instance, value: model.profile?.instance ?? "—")
            }

            // PLUG-6: секция «Расширения» — пункты плагинов из profileMenu.
            if !model.profileMenuItems.isEmpty {
                Section(L10n.extensions) {
                    ForEach(model.profileMenuItems) { item in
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

            // UIX-11-2: секция «Безопасность» (смена пароля, фаза AUTH).
            Section(L10n.security) {
                Button(L10n.changePassword) {
                    showPasswordSheet = true
                }
            }

            // UIX-11-2: секция «Выход» — ревок сессии, очистка Keychain, LoginView.
            Section(L10n.logoutSection) {
                Button(L10n.logout, role: .destructive) {
                    Task { await model.logout() }
                }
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
            await model.loadProfileMenu()
        }
        .sheet(isPresented: $showNameEditor) {
            nameEditor
        }
        .sheet(isPresented: $showPasswordSheet) {
            ChangePasswordSheet()
        }
    }

    /// Аватар UIX-11-2: Circle 88×88 с accent-градиентом (как PlaylistArtwork) и
    /// инициалами (до 2 первых букв имени), белым по центру.
    private var avatar: some View {
        Circle()
            .fill(
                LinearGradient(
                    colors: [
                        Color.accentColor.opacity(0.65),
                        Color.accentColor.opacity(0.25),
                    ],
                    startPoint: .topLeading,
                    endPoint: .bottomTrailing))
            .frame(width: 88, height: 88)
            .overlay {
                Text(initials)
                    .font(.title.bold())
                    .foregroundStyle(.white)
            }
    }

    private var initials: String {
        let name = (model.profile?.displayName ?? "")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        guard !name.isEmpty else { return "" }
        return name
            .split(separator: " ")
            .prefix(2)
            .compactMap(\.first)
            .map(String.init)
            .joined()
            .uppercased()
    }

    private var displayName: String {
        let name = (model.profile?.displayName ?? "")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        return name.isEmpty ? L10n.owner : name
    }

    private var trimmedDraft: String {
        nameDraft.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    /// Шит редактирования имени (UIX-11-2): TextField 1..100 → saveProfile.
    private var nameEditor: some View {
        NavigationStack {
            Form {
                Section(L10n.displayName) {
                    TextField(L10n.displayName, text: $nameDraft)
                        .textInputAutocapitalization(.words)
                        .autocorrectionDisabled()
                        .onChange(of: nameDraft) { _, newValue in
                            if newValue.count > 100 {
                                nameDraft = String(newValue.prefix(100))
                            }
                        }
                }
                if let saveMessage {
                    Text(saveMessage)
                        .foregroundStyle(.red)
                }
            }
            .navigationTitle(L10n.displayName)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(L10n.cancel) { showNameEditor = false }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button(saving ? L10n.saving : L10n.save) { save() }
                        .disabled(saving || trimmedDraft.isEmpty)
                }
            }
        }
        .presentationDetents([.medium])
    }

    private func save() {
        let name = trimmedDraft
        guard !name.isEmpty, name.count <= 100 else { return }
        saving = true
        saveMessage = nil
        Task {
            saveSucceeded = await model.saveProfile(displayName: name)
            saving = false
            if saveSucceeded {
                showNameEditor = false
                UIAccessibility.post(notification: .announcement, argument: L10n.saved)
            } else {
                saveMessage = L10n.errorGeneric
            }
        }
    }
}

/// Шит смены пароля (UIX-11-2, AUTH-7): текущий/новый/повтор → model.changePassword.
private struct ChangePasswordSheet: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss

    @State private var currentPassword = ""
    @State private var newPassword = ""
    @State private var repeatPassword = ""
    @State private var checking = false

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    SecureField(L10n.currentPassword, text: $currentPassword)
                    SecureField(L10n.newPassword, text: $newPassword)
                    SecureField(L10n.repeatPassword, text: $repeatPassword)
                }
                if let message = model.passwordChangeError {
                    Text(message)
                        .foregroundStyle(.red)
                }
            }
            .navigationTitle(L10n.changePassword)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(L10n.cancel) { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button(checking ? L10n.saving : L10n.change) {
                        submit()
                    }
                    // UIX-11-2: disabled, пока новый пуст или не совпал с повтором.
                    .disabled(checking || newPassword.isEmpty || newPassword != repeatPassword)
                }
            }
        }
        .presentationDetents([.medium])
        .onAppear {
            model.clearPasswordChangeError()
        }
    }

    private func submit() {
        checking = true
        let old = currentPassword
        let new = newPassword
        Task {
            let ok = await model.changePassword(old: old, new: new)
            checking = false
            if ok {
                dismiss()
            }
        }
    }
}
