import Foundation

struct MBCoreError: LocalizedError, Sendable {
    let message: String
    let code: Int32
    var errorDescription: String? { message }
}

/// Детали плейлиста (API-1, GET /api/v1/playlists/{id}): поля плейлиста + items-[Track].
struct PlaylistDetail: Decodable, Sendable {
    let id: String
    let name: String
    let description: String?
    let visibility: String
    let trackCount: Int
    let items: [Track]

    enum CodingKeys: String, CodingKey {
        case id, name, description, visibility, items
        case trackCount = "track_count"
    }
}

/// Обёртка над C-API mbcore (core/include/mbcore/capi.h).
/// Бизнес-логика — в C++ ядре; здесь только вызовы и декодирование JSON.
///
/// `CoreClient` — actor: C-клиент не потокобезопасен (capi.h §«потокобезопасность»),
/// поэтому все обращения сериализуются на одном акторе (docs/audit/ui.md U1).
actor CoreClient {
    nonisolated(unsafe) private let handle: OpaquePointer?
    /// Кольцевой лог приложения (LOG-4): net-события всех вызовов C-API.
    private let log: LogStore

    init(baseURL: String, token: String, log: LogStore) {
        self.log = log
        handle = mbcoreClientCreate(baseURL, token)
    }

    deinit {
        if let handle { mbcoreClientDestroy(handle) }
    }

    func albums(sort: String = "year") throws -> [Album] {
        let data = try call("albums") {
            try json { json, error in
                mbcoreAlbums(handle, sort, json, error)
            }
        }
        return try JSONDecoder().decode(Items<Album>.self, from: data).items
    }

    func album(id: Int64) throws -> AlbumDetail {
        let data = try call("album") {
            try json { json, error in
                mbcoreAlbum(handle, id, json, error)
            }
        }
        return try JSONDecoder().decode(AlbumDetail.self, from: data)
    }

    func artists() throws -> [Artist] {
        let data = try call("artists") {
            try json { json, error in
                mbcoreArtists(handle, json, error)
            }
        }
        return try JSONDecoder().decode(Items<Artist>.self, from: data).items
    }

    func search(_ query: String) throws -> [Track] {
        let data = try call("search") {
            try json { json, error in
                mbcoreSearch(handle, query, json, error)
            }
        }
        return try JSONDecoder().decode(Items<Track>.self, from: data).items
    }

    func tracks() throws -> [Track] {
        let data = try call("tracks") {
            try jsonString { error in
                mbcoreTracks(handle, error)
            }
        }
        return try JSONDecoder().decode(Items<Track>.self, from: data).items
    }

    func playlists() throws -> [Playlist] {
        let data = try call("playlists") {
            try jsonString { error in
                mbcorePlaylists(handle, error)
            }
        }
        return try JSONDecoder().decode(Items<Playlist>.self, from: data).items
    }

    /// Детали плейлиста (API-1): поля плейлиста + items-[Track].
    func playlistDetail(id: String) throws -> PlaylistDetail {
        let data = try call("playlistDetail") {
            try jsonString { error in
                mbcorePlaylistDetail(handle, id, error)
            }
        }
        return try JSONDecoder().decode(PlaylistDetail.self, from: data)
    }

    /// Создать плейлист (API-4): POST /api/v1/playlists → Playlist.
    func playlistCreate(name: String, description: String) throws -> Playlist {
        let data = try call("playlistCreate") {
            try jsonString { error in
                mbcorePlaylistCreate(handle, name, description, error)
            }
        }
        return try JSONDecoder().decode(Playlist.self, from: data)
    }

    /// Добавить трек в плейлист (API-5): POST /playlists/{id}/items.
    func playlistAddTrack(playlistID: String, trackID: String) throws {
        _ = try call("playlistAddTrack") {
            try jsonString { error in
                mbcorePlaylistAddTrack(handle, playlistID, trackID, error)
            }
        }
    }

    /// Убрать трек из плейлиста (API-5): DELETE /playlists/{id}/items.
    func playlistRemoveTrack(playlistID: String, trackID: String) throws {
        _ = try call("playlistRemoveTrack") {
            try jsonString { error in
                mbcorePlaylistRemoveTrack(handle, playlistID, trackID, error)
            }
        }
    }

    func providers() throws -> [Provider] {
        let data = try call("providers") {
            try jsonString { error in
                mbcoreProviders(handle, error)
            }
        }
        return try JSONDecoder().decode(Items<Provider>.self, from: data).items
    }

    /// Избранное из кэша mbcore (при первом вызове — GET /favorites).
    func favoritesCached() throws -> Favorites {
        let data = try call("favoritesCached") {
            try jsonString { error in
                mbcoreFavoritesCached(handle, error)
            }
        }
        return try JSONDecoder().decode(Favorites.self, from: data)
    }

    /// Оптимистичный toggle избранного с откатом при ошибке сервера (внутри mbcore).
    func favoriteToggle(kind: String, id: String, on: Bool) throws {
        _ = try call("favoriteToggle") {
            try jsonString { error in
                mbcoreFavoriteToggle(handle, kind, id, on ? 1 : 0, error)
            }
        }
    }

    /// Чтение состояния избранного из кэша mbcore (без сетевого запроса).
    func isFavorite(kind: String, id: String) throws -> Bool {
        guard handle != nil else { throw MBCoreError(message: "mbcore client not initialized", code: -1) }
        var isFavorite: Int32 = 0
        var errorPointer: UnsafeMutablePointer<CChar>?
        defer {
            if let errorPointer { mbFree(errorPointer) }
        }
        let code = mbcoreIsFavorite(handle, kind, id, &isFavorite, &errorPointer)
        guard code == MBCORE_OK else {
            throw MBCoreError(
                message: errorPointer.map { String(cString: $0) } ?? "mbcore error \(code)",
                code: code)
        }
        return isFavorite != 0
    }

    func playsRecent(limit: Int) throws -> [RecentPlay] {
        // BUG-20: необязательный вызов — на втором клиенте.
        let data = try call("playsRecent", secondary: true) {
            try jsonString { error in
                mbcorePlaysRecent(handle, Int32(limit), error)
            }
        }
        return try JSONDecoder().decode(Items<RecentPlay>.self, from: data).items
    }

    /// Загрузка файла на сервер (multipart). Ответ: {"id","status"} — задача импорта.
    /// Байты передаются как [UInt8]-буфер с указателем; пустой Data даёт NULL-указатель и длину 0.
    func upload(filename: String, data: Data) throws -> UploadJob {
        let response = try call("upload") {
            try jsonString { error in
                data.withUnsafeBytes { rawBuffer in
                    mbcoreUpload(
                        handle, filename,
                        rawBuffer.baseAddress?.assumingMemoryBound(to: CChar.self),
                        rawBuffer.count, error)
                }
            }
        }
        return try JSONDecoder().decode(UploadJob.self, from: response)
    }

    /// Статус задачи сервера: парсим только id/status/progress, остальное игнорируется.
    func job(id: String) throws -> JobStatus {
        let data = try call("job") {
            try jsonString { error in
                mbcoreJobGet(handle, id, error)
            }
        }
        return try JSONDecoder().decode(JobStatus.self, from: data)
    }

    /// Рекомендации для библиотеки — seed выбирает mbcore (U3).
    func recommendationsForLibrary(limit: Int) throws -> [RecommendationCard] {
        // BUG-20: необязательный вызов — на втором клиенте.
        let data = try call("recommendationsForLibrary", secondary: true) {
            try jsonString { error in
                mbcoreRecommendationsForLibrary(handle, Int32(limit), error)
            }
        }
        return try JSONDecoder().decode(Items<RecommendationCard>.self, from: data).items
    }

    /// Профиль владельца сервера (mbcoreProfile): имя, actor, instance.
    func profile() throws -> Profile {
        let data = try call("profile") {
            try jsonString { error in
                mbcoreProfile(handle, error)
            }
        }
        return try JSONDecoder().decode(Profile.self, from: data)
    }

    /// Смена отображаемого имени владельца. JSON-ответ игнорируется.
    func profileSet(displayName: String) throws {
        _ = try call("profileSet") {
            try jsonString { error in
                mbcoreProfileSet(handle, displayName, error)
            }
        }
    }

    /// Включение/выключение провайдера на сервере. JSON-ответ игнорируется.
    func setProviderEnabled(id: String, enabled: Bool) throws {
        _ = try call("setProviderEnabled") {
            try jsonString { error in
                mbcoreProviderSetEnabled(handle, id, enabled ? 1 : 0, error)
            }
        }
    }

    func streamUrl(trackId: Int64) throws -> URL {
        let data = try call("streamUrl") {
            guard handle != nil else {
                throw MBCoreError(message: "mbcore client not initialized", code: -1)
            }
            var urlPointer: UnsafeMutablePointer<CChar>?
            var errorPointer: UnsafeMutablePointer<CChar>?
            defer {
                if let urlPointer { mbFree(urlPointer) }
                if let errorPointer { mbFree(errorPointer) }
            }
            let code = mbcoreStreamUrl(handle, trackId, &urlPointer, &errorPointer)
            guard code == MBCORE_OK, let urlPointer else {
                throw MBCoreError(
                    message: errorPointer.map { String(cString: $0) } ?? "mbcore error \(code)",
                    code: code)
            }
            return Data(String(cString: urlPointer).utf8)
        }
        guard let url = URL(string: String(decoding: data, as: UTF8.self)) else {
            throw MBCoreError(message: "invalid stream url", code: MBCORE_ERR_INTERNAL)
        }
        return url
    }

    /// Обложка альбома: GET /api/v1/artwork/{id} с Bearer и дисковым кэшем в mbcore.
    func artworkFetch(artworkID: String, cacheDir: String) throws -> ArtworkFile {
        // BUG-20: необязательный вызов — на втором клиенте.
        let data = try call("artworkFetch", secondary: true) {
            try jsonString { error in
                mbcoreArtworkFetch(handle, artworkID, cacheDir, error)
            }
        }
        return try JSONDecoder().decode(ArtworkFile.self, from: data)
    }

    /// Скробблинг события воспроизведения (event: "play"|"complete").
    func scrobble(trackId: Int64, event: String, position: Double, duration: Double) throws {
        // BUG-20: необязательный вызов — на втором клиенте.
        _ = try call("scrobble", secondary: true) {
            try jsonString { error in
                mbcoreScrobble(handle, trackId, event, position, duration, error)
            }
        }
    }

    // MARK: Очередь / тексты / паки / квоты

    /// Наполняет очередь mbcore списком треков; возвращает число треков в очереди.
    func queueSetTracks(_ tracks: [Track]) throws -> Int {
        let jsonData = try JSONEncoder().encode(tracks)
        let tracksJSON = String(data: jsonData, encoding: .utf8) ?? "[]"
        let data = try call("queueSetTracks") {
            try jsonString { error in
                mbcoreQueueSetTracks(handle, tracksJSON, error)
            }
        }
        struct QueueCount: Decodable { let count: Int }
        return try JSONDecoder().decode(QueueCount.self, from: data).count
    }

    /// «Играть далее» (API-2): вставить трек после текущего; возвращает число в очереди.
    func queueInsertNext(_ track: Track) throws -> Int {
        let jsonData = try JSONEncoder().encode(track)
        let trackJSON = String(data: jsonData, encoding: .utf8) ?? "{}"
        let data = try call("queueInsertNext") {
            try jsonString { error in
                mbcoreQueueInsertNext(handle, trackJSON, error)
            }
        }
        struct QueueCount: Decodable { let count: Int }
        return try JSONDecoder().decode(QueueCount.self, from: data).count
    }

    func queueCurrent() throws -> Track? {
        let data = try call("queueCurrent") {
            try jsonString { error in
                mbcoreQueueCurrent(handle, error)
            }
        }
        return try Self.trackOrNull(data)
    }

    func queueNext() throws -> Track? {
        let data = try call("queueNext") {
            try jsonString { error in
                mbcoreQueueNext(handle, error)
            }
        }
        return try Self.trackOrNull(data)
    }

    func queuePrevious() throws -> Track? {
        let data = try call("queuePrevious") {
            try jsonString { error in
                mbcoreQueuePrevious(handle, error)
            }
        }
        return try Self.trackOrNull(data)
    }

    /// Включает/выключает перемешивание очереди mbcore (Queue::setShuffle).
    func queueSetShuffle(on: Bool) throws {
        _ = try call("queueSetShuffle") {
            try jsonString { error in
                mbcoreQueueSetShuffle(handle, on ? 1 : 0, error)
            }
        }
    }

    /// Треки после текущего в порядке воспроизведения mbcore (current не меняет).
    func queueUpcoming() throws -> [Track] {
        let data = try call("queueUpcoming") {
            try jsonString { error in
                mbcoreQueueUpcoming(handle, error)
            }
        }
        return try JSONDecoder().decode(Items<Track>.self, from: data).items
    }

    /// Текст песни: GET /api/v1/tracks/{id}/lyrics → {plain,synced,source}.
    func lyrics(trackId: Int64) throws -> Lyrics {
        // BUG-20: необязательный вызов — на втором клиенте.
        let data = try call("lyrics", secondary: true) {
            try jsonString { error in
                mbcoreLyrics(handle, trackId, error)
            }
        }
        return try JSONDecoder().decode(Lyrics.self, from: data)
    }

    func packs() throws -> [Pack] {
        let data = try call("packs") {
            try jsonString { error in
                mbcorePacks(handle, error)
            }
        }
        return try JSONDecoder().decode(Items<Pack>.self, from: data).items
    }

    func quotas() throws -> [Quota] {
        let data = try call("quotas") {
            try jsonString { error in
                mbcoreQuotas(handle, error)
            }
        }
        return try JSONDecoder().decode(Items<Quota>.self, from: data).items
    }

    private static func trackOrNull(_ data: Data) throws -> Track? {
        if String(data: data, encoding: .utf8) == "null" { return nil }
        return try JSONDecoder().decode(Track.self, from: data)
    }

    // MARK: Логирование вызовов C-API (LOG-4)

    /// Общий хелпер всех JSON-вызовов C-API: имя операции, ok/err и время в мс.
    /// BUG-20: `secondary` помечает вызовы второго клиента суффиксом «(s)» —
    /// в логе видно, какой actor обслужил вызов (`lyrics (s) → start`).
    private func call(_ name: String, secondary: Bool = false, _ body: () throws -> Data) throws -> Data {
        let start = ContinuousClock.now
        let label = secondary ? "\(name) (s)" : name
        modelLog("net", "\(label) → start")
        do {
            let data = try body()
            modelLog("net", "\(label) → ok \(ms(start))ms")
            return data
        } catch let error as MBCoreError {
            modelLog("net", "\(label) → err(\(error.code)) \(ms(start))ms \(error.message)")
            throw error
        }
    }

    /// Длительность от старта в миллисекундах.
    private func ms(_ start: ContinuousClock.Instant) -> Int64 {
        let duration = ContinuousClock.now - start
        return Int64(duration / .milliseconds(1))
    }

    /// Запись в лог-стор: LogStore — MainActor, CoreClient — actor, поэтому запись
    /// планируется на MainActor (для одного actor'а порядок задач сохраняется).
    private func modelLog(_ category: String, _ message: String) {
        let log = self.log
        Task { @MainActor in
            log.append(category, message)
        }
    }

    private typealias JSONCall =
        (UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?,
         UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?) -> Int32

    private func json(_ call: JSONCall) throws -> Data {
        guard handle != nil else { throw MBCoreError(message: "mbcore client not initialized", code: -1) }
        var jsonPointer: UnsafeMutablePointer<CChar>?
        var errorPointer: UnsafeMutablePointer<CChar>?
        defer {
            if let jsonPointer { mbFree(jsonPointer) }
            if let errorPointer { mbFree(errorPointer) }
        }
        let code = call(&jsonPointer, &errorPointer)
        guard code == MBCORE_OK, let jsonPointer else {
            throw MBCoreError(
                message: errorPointer.map { String(cString: $0) } ?? "mbcore error \(code)",
                code: code)
        }
        return Data(String(cString: jsonPointer).utf8)
    }

    /// Вариант вызова, где C-функция сама возвращает JSON (char*) или NULL + текст ошибки в out_err.
    private typealias StringCall =
        (UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?) -> UnsafeMutablePointer<CChar>?

    private func jsonString(_ call: StringCall) throws -> Data {
        guard handle != nil else { throw MBCoreError(message: "mbcore client not initialized", code: -1) }
        var errorPointer: UnsafeMutablePointer<CChar>?
        defer {
            if let errorPointer { mbFree(errorPointer) }
        }
        guard let jsonPointer = call(&errorPointer) else {
            // BUG-21: char*-функции не возвращают код ошибки (только NULL + out_err),
            // поэтому транспортный сбой распознаём по префиксу текста, который кладёт
            // capi.cpp из ApiError.message ("transport: …"). Иначе — INTERNAL, как раньше.
            let message = errorPointer.map { String(cString: $0) } ?? "mbcore internal error"
            let code: Int32 = message.hasPrefix("transport:")
                ? MBCORE_ERR_TRANSPORT
                : MBCORE_ERR_INTERNAL
            throw MBCoreError(message: message, code: code)
        }
        defer { mbFree(jsonPointer) }
        return Data(String(cString: jsonPointer).utf8)
    }
}
