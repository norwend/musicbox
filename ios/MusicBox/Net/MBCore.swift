import Foundation

struct MBCoreError: LocalizedError, Sendable {
    let message: String
    let code: Int32
    var errorDescription: String? { message }
}

/// AUTH-7: результат mbcoreLogin/mbcoreChangePassword (expires_at не нужен UI).
struct AuthSession: Decodable, Sendable {
    let token: String
    let profile: Profile?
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
/// ASYNC-1/2: C-хэндл mbcore потокобезопасен (capi.h §«потокобезопасность»),
/// поэтому `CoreClient` — НЕ actor: каждый публичный метод уходит в
/// `Task.detached` и C-вызов выполняется вне MainActor и вне сериализации.
/// Один экземпляр на приложение; второй клиент/пул клиентов не нужны.
final class CoreClient: @unchecked Sendable {
    private let handle: OpaquePointer?
    /// Кольцевой лог приложения (LOG-4): net-события всех вызовов C-API.
    private let log: LogStore

    init(baseURL: String, token: String, log: LogStore) {
        self.log = log
        handle = mbcoreClientCreate(baseURL, token)
    }

    deinit {
        if let handle { mbcoreClientDestroy(handle) }
    }

    // MARK: Библиотека

    func albums(sort: String = "year") async throws -> [Album] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("albums", log: log) {
                try CoreClient.json(handle) { json, error in
                    mbcoreAlbums(handle, sort, json, error)
                }
            }
            return try JSONDecoder().decode(Items<Album>.self, from: data).items
        }.value
    }

    func album(id: Int64) async throws -> AlbumDetail {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("album", log: log) {
                try CoreClient.json(handle) { json, error in
                    mbcoreAlbum(handle, id, json, error)
                }
            }
            return try JSONDecoder().decode(AlbumDetail.self, from: data)
        }.value
    }

    func artists() async throws -> [Artist] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("artists", log: log) {
                try CoreClient.json(handle) { json, error in
                    mbcoreArtists(handle, json, error)
                }
            }
            return try JSONDecoder().decode(Items<Artist>.self, from: data).items
        }.value
    }

    func search(_ query: String) async throws -> [Track] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("search", log: log) {
                try CoreClient.json(handle) { json, error in
                    mbcoreSearch(handle, query, json, error)
                }
            }
            return try JSONDecoder().decode(Items<Track>.self, from: data).items
        }.value
    }

    func tracks() async throws -> [Track] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("tracks", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreTracks(handle, error)
                }
            }
            return try JSONDecoder().decode(Items<Track>.self, from: data).items
        }.value
    }

    func playlists() async throws -> [Playlist] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("playlists", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcorePlaylists(handle, error)
                }
            }
            return try JSONDecoder().decode(Items<Playlist>.self, from: data).items
        }.value
    }

    /// Детали плейлиста (API-1): поля плейлиста + items-[Track].
    func playlistDetail(id: String) async throws -> PlaylistDetail {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("playlistDetail", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcorePlaylistDetail(handle, id, error)
                }
            }
            return try JSONDecoder().decode(PlaylistDetail.self, from: data)
        }.value
    }

    /// Создать плейлист (API-4): POST /api/v1/playlists → Playlist.
    func playlistCreate(name: String, description: String) async throws -> Playlist {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("playlistCreate", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcorePlaylistCreate(handle, name, description, error)
                }
            }
            return try JSONDecoder().decode(Playlist.self, from: data)
        }.value
    }

    /// Добавить трек в плейлист (API-5): POST /playlists/{id}/items.
    func playlistAddTrack(playlistID: String, trackID: String) async throws {
        try await Task.detached(priority: .userInitiated) { [self] in
            _ = try CoreClient.call("playlistAddTrack", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcorePlaylistAddTrack(handle, playlistID, trackID, error)
                }
            }
        }.value
    }

    /// Убрать трек из плейлиста (API-5): DELETE /playlists/{id}/items.
    func playlistRemoveTrack(playlistID: String, trackID: String) async throws {
        try await Task.detached(priority: .userInitiated) { [self] in
            _ = try CoreClient.call("playlistRemoveTrack", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcorePlaylistRemoveTrack(handle, playlistID, trackID, error)
                }
            }
        }.value
    }

    func providers() async throws -> [Provider] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("providers", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreProviders(handle, error)
                }
            }
            return try JSONDecoder().decode(Items<Provider>.self, from: data).items
        }.value
    }

    // MARK: Избранное

    /// Избранное из кэша mbcore (при первом вызове — GET /favorites).
    func favoritesCached() async throws -> Favorites {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("favoritesCached", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreFavoritesCached(handle, error)
                }
            }
            return try JSONDecoder().decode(Favorites.self, from: data)
        }.value
    }

    /// Оптимистичный toggle избранного с откатом при ошибке сервера (внутри mbcore).
    func favoriteToggle(kind: String, id: String, on: Bool) async throws {
        try await Task.detached(priority: .userInitiated) { [self] in
            _ = try CoreClient.call("favoriteToggle", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreFavoriteToggle(handle, kind, id, on ? 1 : 0, error)
                }
            }
        }.value
    }

    /// Чтение состояния избранного из кэша mbcore (без сетевого запроса).
    func isFavorite(kind: String, id: String) async throws -> Bool {
        try await Task.detached(priority: .userInitiated) { [self] in
            try CoreClient.readIsFavorite(handle: handle, kind: kind, id: id)
        }.value
    }

    func playsRecent(limit: Int) async throws -> [RecentPlay] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("playsRecent", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcorePlaysRecent(handle, Int32(limit), error)
                }
            }
            return try JSONDecoder().decode(Items<RecentPlay>.self, from: data).items
        }.value
    }

    /// Загрузка файла на сервер (multipart). Ответ: {"id","status"} — задача импорта.
    /// Байты передаются как [UInt8]-буфер с указателем; пустой Data даёт NULL-указатель и длину 0.
    func upload(filename: String, data: Data) async throws -> UploadJob {
        try await Task.detached(priority: .userInitiated) { [self] in
            let response = try CoreClient.call("upload", log: log) {
                try CoreClient.jsonString(handle) { error in
                    data.withUnsafeBytes { rawBuffer in
                        mbcoreUpload(
                            handle, filename,
                            rawBuffer.baseAddress?.assumingMemoryBound(to: CChar.self),
                            rawBuffer.count, error)
                    }
                }
            }
            return try JSONDecoder().decode(UploadJob.self, from: response)
        }.value
    }

    /// Статус задачи сервера: парсим только id/status/progress, остальное игнорируется.
    func job(id: String) async throws -> JobStatus {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("job", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreJobGet(handle, id, error)
                }
            }
            return try JSONDecoder().decode(JobStatus.self, from: data)
        }.value
    }

    /// Рекомендации для библиотеки — seed выбирает mbcore (U3).
    func recommendationsForLibrary(limit: Int) async throws -> [RecommendationCard] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("recommendationsForLibrary", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreRecommendationsForLibrary(handle, Int32(limit), error)
                }
            }
            return try JSONDecoder().decode(Items<RecommendationCard>.self, from: data).items
        }.value
    }

    // MARK: Профиль и провайдеры

    /// Профиль владельца сервера (mbcoreProfile): имя, actor, instance.
    func profile() async throws -> Profile {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("profile", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreProfile(handle, error)
                }
            }
            return try JSONDecoder().decode(Profile.self, from: data)
        }.value
    }

    /// Смена отображаемого имени владельца. JSON-ответ игнорируется.
    func profileSet(displayName: String) async throws {
        try await Task.detached(priority: .userInitiated) { [self] in
            _ = try CoreClient.call("profileSet", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreProfileSet(handle, displayName, error)
                }
            }
        }.value
    }

    // MARK: Авторизация (AUTH-7)

    /// Вход владельца: POST /api/v1/auth/login без Bearer (mbcoreLogin).
    func login(username: String, password: String) async throws -> AuthSession {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("login", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreLogin(handle, username, password, error)
                }
            }
            return try JSONDecoder().decode(AuthSession.self, from: data)
        }.value
    }

    /// Выход: POST /api/v1/auth/logout с текущим Bearer (mbcoreLogout).
    func logout() async throws {
        try await Task.detached(priority: .userInitiated) { [self] in
            _ = try CoreClient.call("logout", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreLogout(handle, error)
                }
            }
        }.value
    }

    /// Смена пароля: POST /api/v1/auth/change-password; возвращает новый токен.
    func changePassword(oldPassword: String, newPassword: String) async throws -> AuthSession {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("changePassword", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreChangePassword(handle, oldPassword, newPassword, error)
                }
            }
            return try JSONDecoder().decode(AuthSession.self, from: data)
        }.value
    }

    /// Включение/выключение провайдера на сервере. JSON-ответ игнорируется.
    func setProviderEnabled(id: String, enabled: Bool) async throws {
        try await Task.detached(priority: .userInitiated) { [self] in
            _ = try CoreClient.call("setProviderEnabled", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreProviderSetEnabled(handle, id, enabled ? 1 : 0, error)
                }
            }
        }.value
    }

    // MARK: Воспроизведение и обложки

    func streamUrl(trackId: Int64) async throws -> URL {
        let text = try await Task.detached(priority: .userInitiated) { [self] in
            try CoreClient.streamURLString(handle: handle, trackId: trackId)
        }.value
        guard let url = URL(string: text) else {
            throw MBCoreError(message: "invalid stream url", code: MBCORE_ERR_INTERNAL)
        }
        return url
    }

    /// Обложка альбома: GET /api/v1/artwork/{id} с Bearer и дисковым кэшем в mbcore.
    func artworkFetch(artworkID: String, cacheDir: String) async throws -> ArtworkFile {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("artworkFetch", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreArtworkFetch(handle, artworkID, cacheDir, error)
                }
            }
            return try JSONDecoder().decode(ArtworkFile.self, from: data)
        }.value
    }

    /// Скробблинг события воспроизведения (event: "play"|"complete").
    func scrobble(trackId: Int64, event: String, position: Double, duration: Double) async throws {
        try await Task.detached(priority: .userInitiated) { [self] in
            _ = try CoreClient.call("scrobble", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreScrobble(handle, trackId, event, position, duration, error)
                }
            }
        }.value
    }

    // MARK: Плагины v4 (PLUG-9/PLUG-10)

    /// Лента одним вызовом: GET /api/v1/feed → секции ядра и плагинов.
    func feed() async throws -> [FeedSection] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("feed", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreFeed(handle, error)
                }
            }
            return try JSONDecoder().decode(FeedResponse.self, from: data).sections
        }.value
    }

    /// Пункты меню трека от плагинов: GET /api/v1/tracks/{id}/menu.
    func trackMenu(trackId: Int64) async throws -> [PluginMenuItem] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("trackMenu", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreTrackMenu(handle, trackId, error)
                }
            }
            return try JSONDecoder().decode(Items<PluginMenuItem>.self, from: data).items
        }.value
    }

    /// Пункты «Расширения» профиля: GET /api/v1/plugins/menu/profile.
    func profileMenu() async throws -> [PluginMenuItem] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("profileMenu", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreProfileMenu(handle, error)
                }
            }
            return try JSONDecoder().decode(Items<PluginMenuItem>.self, from: data).items
        }.value
    }

    /// Пункты «Расширения» сервера: GET /api/v1/plugins/menu/server.
    func serverMenu() async throws -> [PluginMenuItem] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("serverMenu", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreServerMenu(handle, error)
                }
            }
            return try JSONDecoder().decode(Items<PluginMenuItem>.self, from: data).items
        }.value
    }

    /// Действие пункта меню плагина: POST /plugins/{id}/actions/{aid}.
    func pluginAction(pluginId: String, actionId: String,
                      payloadJSON: String) async throws -> PluginActionResponse {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("pluginAction", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcorePluginAction(handle, pluginId, actionId, payloadJSON, error)
                }
            }
            return try JSONDecoder().decode(PluginActionResponse.self, from: data)
        }.value
    }

    // MARK: Очередь / тексты / паки / квоты

    /// Наполняет очередь mbcore списком треков; возвращает число треков в очереди.
    func queueSetTracks(_ tracks: [Track]) async throws -> Int {
        try await Task.detached(priority: .userInitiated) { [self] in
            let jsonData = try JSONEncoder().encode(tracks)
            let tracksJSON = String(data: jsonData, encoding: .utf8) ?? "[]"
            let data = try CoreClient.call("queueSetTracks", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreQueueSetTracks(handle, tracksJSON, error)
                }
            }
            struct QueueCount: Decodable { let count: Int }
            return try JSONDecoder().decode(QueueCount.self, from: data).count
        }.value
    }

    /// «Играть далее» (API-2): вставить трек после текущего; возвращает число в очереди.
    func queueInsertNext(_ track: Track) async throws -> Int {
        try await Task.detached(priority: .userInitiated) { [self] in
            let jsonData = try JSONEncoder().encode(track)
            let trackJSON = String(data: jsonData, encoding: .utf8) ?? "{}"
            let data = try CoreClient.call("queueInsertNext", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreQueueInsertNext(handle, trackJSON, error)
                }
            }
            struct QueueCount: Decodable { let count: Int }
            return try JSONDecoder().decode(QueueCount.self, from: data).count
        }.value
    }

    func queueCurrent() async throws -> Track? {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("queueCurrent", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreQueueCurrent(handle, error)
                }
            }
            return try CoreClient.trackOrNull(data)
        }.value
    }

    func queueNext() async throws -> Track? {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("queueNext", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreQueueNext(handle, error)
                }
            }
            return try CoreClient.trackOrNull(data)
        }.value
    }

    func queuePrevious() async throws -> Track? {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("queuePrevious", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreQueuePrevious(handle, error)
                }
            }
            return try CoreClient.trackOrNull(data)
        }.value
    }

    /// Включает/выключает перемешивание очереди mbcore (Queue::setShuffle).
    func queueSetShuffle(on: Bool) async throws {
        try await Task.detached(priority: .userInitiated) { [self] in
            _ = try CoreClient.call("queueSetShuffle", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreQueueSetShuffle(handle, on ? 1 : 0, error)
                }
            }
        }.value
    }

    /// Треки после текущего в порядке воспроизведения mbcore (current не меняет).
    func queueUpcoming() async throws -> [Track] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("queueUpcoming", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreQueueUpcoming(handle, error)
                }
            }
            return try JSONDecoder().decode(Items<Track>.self, from: data).items
        }.value
    }

    /// Текст песни: GET /api/v1/tracks/{id}/lyrics → {plain,synced,source}.
    func lyrics(trackId: Int64) async throws -> Lyrics {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("lyrics", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreLyrics(handle, trackId, error)
                }
            }
            return try JSONDecoder().decode(Lyrics.self, from: data)
        }.value
    }

    func packs() async throws -> [Pack] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("packs", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcorePacks(handle, error)
                }
            }
            return try JSONDecoder().decode(Items<Pack>.self, from: data).items
        }.value
    }

    func quotas() async throws -> [Quota] {
        try await Task.detached(priority: .userInitiated) { [self] in
            let data = try CoreClient.call("quotas", log: log) {
                try CoreClient.jsonString(handle) { error in
                    mbcoreQuotas(handle, error)
                }
            }
            return try JSONDecoder().decode(Items<Quota>.self, from: data).items
        }.value
    }

    // MARK: C-вызовы с прямым результатом (static: выполняются в detached)

    private static func trackOrNull(_ data: Data) throws -> Track? {
        if String(data: data, encoding: .utf8) == "null" { return nil }
        return try JSONDecoder().decode(Track.self, from: data)
    }

    private static func readIsFavorite(handle: OpaquePointer?, kind: String, id: String) throws -> Bool {
        guard handle != nil else {
            throw MBCoreError(message: "mbcore client not initialized", code: -1)
        }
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

    private static func streamURLString(handle: OpaquePointer?, trackId: Int64) throws -> String {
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
        return String(cString: urlPointer)
    }

    // MARK: Логирование вызовов C-API (LOG-4)

    /// Общий хелпер всех JSON-вызовов C-API: имя операции, ok/err и время в мс.
    /// Клиент один (ASYNC-2): суффиксов «(s)»/«(p1..3)» в логе больше нет.
    private static func call(_ name: String, log: LogStore, _ body: () throws -> Data) throws -> Data {
        let start = ContinuousClock.now
        modelLog(log, "net", "\(name) → start")
        do {
            let data = try body()
            modelLog(log, "net", "\(name) → ok \(ms(start))ms")
            return data
        } catch let error as MBCoreError {
            modelLog(log, "net", "\(name) → err(\(error.code)) \(ms(start))ms \(error.message)")
            throw error
        }
    }

    /// Длительность от старта в миллисекундах.
    private static func ms(_ start: ContinuousClock.Instant) -> Int64 {
        let duration = ContinuousClock.now - start
        return Int64(duration / .milliseconds(1))
    }

    /// Запись в лог-стор: LogStore — MainActor, поэтому запись планируется на
    /// MainActor (для одного источника задач порядок сохраняется).
    private static func modelLog(_ log: LogStore, _ category: String, _ message: String) {
        Task { @MainActor in
            log.append(category, message)
        }
    }

    private typealias JSONCall =
        (UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?,
         UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?) -> Int32

    private static func json(_ handle: OpaquePointer?, _ call: JSONCall) throws -> Data {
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

    private static func jsonString(_ handle: OpaquePointer?, _ call: StringCall) throws -> Data {
        guard handle != nil else { throw MBCoreError(message: "mbcore client not initialized", code: -1) }
        var errorPointer: UnsafeMutablePointer<CChar>?
        defer {
            if let errorPointer { mbFree(errorPointer) }
        }
        guard let jsonPointer = call(&errorPointer) else {
            throw MBCoreError(
                message: errorPointer.map { String(cString: $0) } ?? "mbcore internal error",
                code: MBCORE_ERR_INTERNAL)
        }
        defer { mbFree(jsonPointer) }
        return Data(String(cString: jsonPointer).utf8)
    }
}
