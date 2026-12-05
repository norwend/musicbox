import SwiftUI
import UniformTypeIdentifiers

/// Один файл в очереди импорта; статус и прогресс обновляются моделью.
@Observable
final class ImportItem: Identifiable {
    let id = UUID()
    let name: String
    var status: String = "uploading"
    var progress: Int = 0
    var message: String?

    init(name: String) {
        self.name = name
    }

    func markDone() {
        status = "done"
        progress = 100
        message = nil
    }

    func markFailed(_ message: String) {
        status = "failed"
        self.message = message
    }
}

/// Экран «Импорт»: выбор аудиофайлов и загрузка на сервер.
/// Оркестрация (чтение/поллинг) — в AppModel; здесь только очередь и прогресс.
struct ImportView: View {
    @Environment(AppModel.self) private var model

    @State private var showingFilePicker = false
    @State private var uploads: [ImportItem] = []
    @State private var alertMessage: String?
    @State private var tasks: [UUID: Task<Void, Never>] = [:]

    var body: some View {
        List {
            Section {
                Button {
                    showingFilePicker = true
                } label: {
                    Label(L10n.chooseFiles, systemImage: "square.and.arrow.down")
                }
            }

            if !uploads.isEmpty {
                Section(L10n.uploadingSection) {
                    ForEach(uploads) { item in
                        HStack(spacing: 12) {
                            Text(item.name)
                            Spacer()
                            statusView(for: item)
                        }
                    }
                }
            }
        }
        .navigationTitle(L10n.importTitle)
        .fileImporter(
            isPresented: $showingFilePicker,
            allowedContentTypes: [.audio],
            allowsMultipleSelection: true
        ) { result in
            switch result {
            case .success(let urls):
                for url in urls {
                    let item = ImportItem(name: url.lastPathComponent)
                    uploads.append(item)
                    tasks[item.id] = Task { await model.importFile(from: url, into: item) }
                }
            case .failure:
                alertMessage = L10n.chooseFailed
            }
        }
        .alert(
            L10n.importTitle,
            isPresented: Binding(
                get: { alertMessage != nil },
                set: { if !$0 { alertMessage = nil } })
        ) {
            Button(L10n.ok, role: .cancel) {}
        } message: {
            Text(alertMessage ?? "")
        }
        .onDisappear {
            for task in tasks.values { task.cancel() }
        }
    }

    @ViewBuilder
    private func statusView(for item: ImportItem) -> some View {
        switch item.status {
        case "done":
            Label(L10n.imported, systemImage: "checkmark.circle.fill")
                .font(.caption)
                .foregroundStyle(.green)
                .accessibilityValue(L10n.imported)
        case "failed":
            Label(item.message ?? L10n.importFailed, systemImage: "exclamationmark.circle.fill")
                .font(.caption)
                .foregroundStyle(.red)
                .accessibilityValue(item.message ?? L10n.importFailed)
        default:
            VStack(alignment: .trailing, spacing: 2) {
                ProgressView()
                Text("\(item.progress)%")
                    .font(.caption2)
                    .foregroundStyle(.secondary)
                    .accessibilityValue("\(item.progress)%")
            }
        }
    }
}
