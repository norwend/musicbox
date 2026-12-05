import Foundation

// Модели — зеркало JSON API (docs/api/openapi.yaml).
// Значения пересекают границу actor `CoreClient`, поэтому все модели Sendable.

struct Items<T: Decodable>: Decodable {
    let items: [T]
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

struct Track: Decodable, Identifiable, Hashable, Sendable {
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
