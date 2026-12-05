import SwiftUI

/// Квоты хранилища акторов (mbcoreQuotas) — только для чтения.
struct QuotasView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List(model.quotas) { quota in
            LabeledContent(
                quota.actor,
                value: ByteCountFormatter.string(
                    fromByteCount: quota.maxBytes,
                    countStyle: .file))
        }
        .navigationTitle(L10n.quotas)
        .statusOverlay(
            StatusOverlay(
                state: model.quotasState,
                isEmpty: model.quotas.isEmpty,
                emptyTitle: L10n.noQuotas,
                emptySystemImage: "externaldrive",
                emptyDescription: Text(L10n.noQuotasDescription),
                retry: { Task { await model.loadQuotas() } },
                bannerOnNonEmpty: true))
        .task { await model.loadQuotas() }
        .refreshable { await model.loadQuotas() }
    }
}

/// Клиентские паки (mbcorePacks) — только для чтения.
struct PacksView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List(model.packs) { pack in
            VStack(alignment: .leading, spacing: 2) {
                Text(pack.name ?? pack.dir)
                    .font(.headline)
                Text(pack.dir)
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
        }
        .navigationTitle(L10n.packs)
        .statusOverlay(
            StatusOverlay(
                state: model.packsState,
                isEmpty: model.packs.isEmpty,
                emptyTitle: L10n.noPacks,
                emptySystemImage: "shippingbox",
                emptyDescription: Text(L10n.noPacksDescription),
                retry: { Task { await model.loadPacks() } },
                bannerOnNonEmpty: true))
        .task { await model.loadPacks() }
        .refreshable { await model.loadPacks() }
    }
}
