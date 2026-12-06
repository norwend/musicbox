import SwiftUI
import UIKit

/// Экран «Логи» (LOG-5): readonly-текст кольцевого буфера приложения,
/// выделение, копирование в буфер обмена (с тостом) и очистка.
struct LogView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        ScrollView {
            Text(model.log.text.isEmpty ? L10n.logsEmpty : model.log.text)
                .font(.caption.monospaced())
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(12)
                .textSelection(.enabled)
        }
        .navigationTitle(L10n.logs)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItemGroup(placement: .topBarTrailing) {
                Button(L10n.logCopy) {
                    UIPasteboard.general.string = model.log.text
                    model.showToast(L10n.logCopied)
                }
                Button(L10n.logClear, role: .destructive) { model.log.clear() }
            }
        }
    }
}
