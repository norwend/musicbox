import Foundation

// Модели — зеркало JSON API (docs/api/openapi.yaml).
// Значения пересекают границу actor `CoreClient`, поэтому все модели Sendable.

struct Items<T: Decodable>: Decodable {
    let items: [T]
}

/// Универсальное JSON-значение для полиморфных полей (напр. `formSchema`).
enum JSONValue: Decodable, Sendable {
    case string(String)
    case number(Double)
    case bool(Bool)
    case object([String: JSONValue])
    case array([JSONValue])
    case null

    init(from decoder: Decoder) throws {
        let container = try decoder.singleValueContainer()
        if container.decodeNil() { self = .null; return }
        if let value = try? container.decode(Bool.self) { self = .bool(value); return }
        if let value = try? container.decode(Double.self) { self = .number(value); return }
        if let value = try? container.decode(String.self) { self = .string(value); return }
        if let value = try? container.decode([JSONValue].self) { self = .array(value); return }
        if let value = try? container.decode([String: JSONValue].self) { self = .object(value); return }
        throw DecodingError.dataCorruptedError(
            in: container, debugDescription: "Unsupported JSON value")
    }

    /// Компактный JSON-текст (валидный) для показа в редакторе.
    var serialized: String {
        switch self {
        case .null: return "null"
        case .bool(let value): return value ? "true" : "false"
        case .number(let value):
            if value == value.rounded() {
                return String(Int64(value))
            }
            return String(value)
        case .string(let value):
            let escaped = value
                .replacingOccurrences(of: "\\", with: "\\\\")
                .replacingOccurrences(of: "\"", with: "\\\"")
                .replacingOccurrences(of: "\n", with: "\\n")
                .replacingOccurrences(of: "\r", with: "\\r")
                .replacingOccurrences(of: "\t", with: "\\t")
            return "\"\(escaped)\""
        case .array(let values):
            return "[\(values.map(\.serialized).joined(separator: ","))]"
        case .object(let values):
            let pairs = values
                .map { "\"\($0.key)\":\($0.value.serialized)" }
                .sorted()
            return "{\(pairs.joined(separator: ","))}"
        }
    }
}

struct Artist: Decodable, Identifiable, Hashable, Sendable {
    let id: Int64
    let name: String
}

struct Album: Decodable, Identifiable, Hashable, Sendable {
    let id: Int64
    let title: String
    let artist: String
    let year: Int
    let genre: String
    let trackCount: Int
    let coverUrl: String?

    enum CodingKeys: String, CodingKey {
        case id, title, artist, year, genre
        case trackCount = "track_count"
        case coverUrl = "cover_url"
    }
}

struct Track: Decodable, Encodable, Identifiable, Hashable, Sendable {
    let id: Int64
    let albumId: Int64
    let title: String
    let artist: String
    let album: String
    let trackNo: Int
    let duration: Int
    let format: String

    enum CodingKeys: String, CodingKey {
        case id, title, artist, album, duration, format
        case albumId = "album_id"
        case trackNo = "track_no"
    }
}

struct AlbumDetail: Decodable, Sendable {
    let id: Int64
    let title: String
    let artist: String
    let year: Int
    let trackCount: Int
    let coverUrl: String?
    let tracks: [Track]

    enum CodingKeys: String, CodingKey {
        case id, title, artist, year, tracks
        case trackCount = "track_count"
        case coverUrl = "cover_url"
    }
}

struct Playlist: Decodable, Identifiable, Hashable, Sendable {
    let id: String
    let name: String
    let description: String?
    let visibility: String
    let trackCount: Int

    enum CodingKeys: String, CodingKey {
        case id, name, description, visibility
        case trackCount = "track_count"
    }
}

struct Provider: Decodable, Identifiable, Sendable {
    let id: String
    let name: String
    let version: String?
    let status: String
    var enabled: Bool
    let capabilities: [String]
    /// JSON Schema конфиг-формы (объект/массив/строка/null) — нормализован в JSON-текст.
    let formSchema: String?

    enum CodingKeys: String, CodingKey {
        case id, name, version, status, enabled, capabilities, formSchema
    }

    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decode(String.self, forKey: .id)
        name = try container.decode(String.self, forKey: .name)
        version = try container.decodeIfPresent(String.self, forKey: .version)
        status = try container.decode(String.self, forKey: .status)
        enabled = try container.decode(Bool.self, forKey: .enabled)
        capabilities = try container.decodeIfPresent([String].self, forKey: .capabilities) ?? []
        formSchema = try Self.readFormSchema(container, key: .formSchema)
    }

    private static func readFormSchema(
        _ container: KeyedDecodingContainer<CodingKeys>, key: CodingKeys
    ) throws -> String? {
        guard container.contains(key) else { return nil }
        let value = try container.decode(JSONValue.self, forKey: key)
        if case .null = value { return nil }
        return value.serialized
    }
}

/// Избранное: три списка из одного ответа mbcoreFavorites.
struct Favorites: Decodable, Sendable {
    let tracks: [Track]
    let albums: [Album]
    let playlists: [Playlist]
}

/// Недавно прослушанный трек (mbcorePlaysRecent).
struct RecentPlay: Decodable, Identifiable, Sendable {
    let track: Track
    let playedAt: String

    var id: String { "\(track.id)-\(playedAt)" }

    enum CodingKeys: String, CodingKey {
        case track
        case playedAt = "played_at"
    }
}

/// Задача загрузки файла (mbcoreUpload): ответ 202 {"id","status"}.
struct UploadJob: Decodable, Sendable {
    let id: String
    let status: String
}

/// Статус серверной задачи (mbcoreJobGet); остальные поля JSON игнорируются декодером.
struct JobStatus: Decodable, Sendable {
    let id: String
    let status: String
    let progress: Int
}

/// Карточка рекомендации аддона (mbcoreRecommendations).
struct RecommendationCard: Decodable, Identifiable, Hashable, Sendable {
    let source: String
    let track: String
    let artist: String
    let reason: String

    var id: String { "\(source)-\(track)-\(artist)" }
}

/// Результат mbcoreArtworkFetch: локальный путь к обложке + флаг кэша.
struct ArtworkFile: Decodable, Sendable {
    let path: String
    let cached: Bool
}

/// Текст песни из mbcoreLyrics: plain — обычный, synced — LRC.
struct Lyrics: Decodable, Sendable {
    let plain: String?
    let synced: String?
    let source: String?
}

/// Пак (клиентский аддон) из mbcorePacks: {items:[{...manifest, dir}]}.
struct Pack: Decodable, Identifiable, Sendable {
    let dir: String
    let name: String?

    var id: String { dir }
}

/// Квота актора из mbcoreQuotas: {items:[{actor,max_bytes}]}.
struct Quota: Decodable, Identifiable, Sendable {
    let actor: String
    let maxBytes: Int64

    var id: String { actor }

    enum CodingKeys: String, CodingKey {
        case actor
        case maxBytes = "max_bytes"
    }
}

/// Профиль владельца сервера (mbcoreProfile). Имя изменяется через mbcoreProfileSet.
struct Profile: Decodable, Sendable {
    var displayName: String
    let actor: String
    let instance: String

    enum CodingKeys: String, CodingKey {
        case displayName = "display_name"
        case actor, instance
    }
}

// MARK: - Плагины v4 (PLUG-4…PLUG-6, PLUG-9)

/// Ответ GET /api/v1/feed (mbcoreFeed): секции ядра и плагинов.
struct FeedResponse: Decodable, Sendable {
    let sections: [FeedSection]
}

/// Секция ленты. kind: recent (items — RecentPlay) или cards (items — FeedCard).
struct FeedSection: Decodable, Identifiable, Sendable {
    let id: String
    let title: String
    let kind: String
    let recentItems: [RecentPlay]
    let cards: [FeedCard]

    enum CodingKeys: String, CodingKey {
        case id, title, kind, items
    }

    init(id: String, title: String, kind: String,
         recentItems: [RecentPlay], cards: [FeedCard]) {
        self.id = id
        self.title = title
        self.kind = kind
        self.recentItems = recentItems
        self.cards = cards
    }

    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decode(String.self, forKey: .id)
        title = try container.decode(String.self, forKey: .title)
        kind = try container.decode(String.self, forKey: .kind)
        if kind == "recent" {
            recentItems = (try? container.decode([RecentPlay].self, forKey: .items)) ?? []
            cards = []
        } else {
            recentItems = []
            cards = (try? container.decode([FeedCard].self, forKey: .items)) ?? []
        }
    }

    var isEmpty: Bool { recentItems.isEmpty && cards.isEmpty }
}

/// Карточка секции cards (PLUG-4-1): album/track/text. Схема расширяема:
/// неизвестный type декодируется и отфильтровывается в AppModel.loadFeed.
struct FeedCard: Decodable, Identifiable, Sendable {
    let type: String
    let itemID: String?
    let title: String?
    let artist: String?
    let subtitle: String?
    let extra: String?
    let artworkURL: String?
    let text: String?
    let action: FeedAction?

    var id: String {
        if let itemID { return "\(type)-\(itemID)" }
        return "\(type)-\(title ?? text ?? "")-\(artist ?? "")"
    }

    enum CodingKeys: String, CodingKey {
        case type, title, artist, subtitle, extra, text, action
        case itemID = "id"
        case artworkURL = "artwork_url"
    }
}

struct FeedAction: Decodable, Sendable {
    let type: String?
    let trackId: Int64?
    let albumId: Int64?

    enum CodingKeys: String, CodingKey {
        case type
        case trackId = "track_id"
        case albumId = "album_id"
    }
}

/// Пункт меню плагина (PLUG-5/PLUG-6, GET /tracks/{id}/menu и /plugins/menu/*).
struct PluginMenuItem: Decodable, Identifiable, Hashable, Sendable {
    let plugin: String
    let itemID: String
    let title: String
    let symbol: String?
    let action: PluginMenuAction

    var id: String { "\(plugin)-\(itemID)" }

    enum CodingKeys: String, CodingKey {
        case plugin, title, symbol, action
        case itemID = "id"
    }
}

struct PluginMenuAction: Decodable, Hashable, Sendable {
    let type: String
    let actionId: String

    enum CodingKeys: String, CodingKey {
        case type
        case actionId = "action_id"
    }
}

/// Ответ POST /api/v1/plugins/{id}/actions/{action_id}: toast/navigate или {}.
struct PluginActionResponse: Decodable, Sendable {
    let toast: String?
    let navigate: PluginNavigate?
}

struct PluginNavigate: Decodable, Sendable {
    let type: String?
    let url: String?
}
