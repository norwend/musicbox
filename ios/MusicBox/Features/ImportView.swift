import Foundation
import SwiftUI
import UniformTypeIdentifiers

/// Экран «Импорт»: выбор аудиофайлов и загрузка на сервер
/// с поллингом статуса задачи (mbcoreUpload → mbcoreJobGet).
struct ImportView: View {
    @Environment(AppModel.self) private var model

    @State private var showingFilePicker = false
    @State private var uploads: [UploadItem] = []
    @State private var alertMessage: String?

    var body: some View {
        List {
            Section {
                Button {
                    showingFilePicker = true
                } label: {
                    Label("Выбрать файлы", systemImage: "square.and.arrow.down")
                }
            }

            if !uploads.isEmpty {
                Section("Загрузка") {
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
        .navigationTitle("Импорт")
        .fileImporter(
            isPresented: $showingFilePicker,
            allowedContentTypes: [.audio],
            allowsMultipleSelection: true
        ) { result in
            switch result {
            case .success(let urls):
                for url in urls {
                    let item = UploadItem(name: url.lastPathComponent)
                    uploads.append(item)
                    Task { await upload(url: url, item: item) }
                }
            case .failure(let error):
                alertMessage = "Не удалось выбрать файлы: \(error.localizedDescription)"
            }
        }
        .alert(
            "Импорт",
            isPresented: Binding(
                get: { alertMessage != nil },
                set: { if !$0 { alertMessage = nil } })
        ) {
            Button("OK", role: .cancel) {}
        } message: {
            Text(alertMessage ?? "")
        }
    }

    @ViewBuilder
    private func statusView(for item: UploadItem) -> some View {
        switch item.status {
        case "done":
            Text("Импортировано")
                .font(.caption)
                .foregroundStyle(.green)
        case "failed":
            Text(item.message ?? "Ошибка")
                .font(.caption)
                .foregroundStyle(.red)
        default:
            ProgressView()
        }
    }

    /// Загрузка одного файла: чтение, mbcoreUpload, поллинг статуса (~30 секунд).
    private func upload(url: URL, item: UploadItem) async {
        let accessed = url.startAccessingSecurityScopedResource()
        defer {
            if accessed { url.stopAccessingSecurityScopedResource() }
        }
        do {
            let data = try Data(contentsOf: url)
            guard let job = await model.upload(filename: url.lastPathComponent, data: data) else {
                item.markFailed(model.errorMessage ?? "Ошибка загрузки")
                return
            }
            for _ in 0..<30 {
                try await Task.sleep(for: .seconds(1))
                guard let status = await model.jobStatus(id: job.id) else {
                    item.markFailed(model.errorMessage ?? "Ошибка проверки статуса")
                    return
                }
                switch status.status {
                case "done":
                    item.status = "done"
                    return
                case "failed":
                    item.markFailed("Сервер не смог импортировать файл")
                    return
                default:
                    continue
                }
            }
            item.markFailed("Превышено время ожидания импорта")
        } catch {
            item.markFailed(error.localizedDescription)
        }
    }
}

/// Один файл в очереди импорта; статус обновляется по ходу загрузки.
@Observable
private final class UploadItem: Identifiable {
    let id = UUID()
    let name: String
    var status: String = "uploading"
    var message: String?

    init(name: String) {
        self.name = name
    }

    func markFailed(_ message: String) {
        status = "failed"
        self.message = message
    }
}
