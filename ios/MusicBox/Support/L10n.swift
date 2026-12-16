import Foundation

/// Централизованные пользовательские строки (ru/en через String Catalog
/// `Localizable.xcstrings`). Источник — английский, переводы — в каталоге.
enum L10n {
    // MARK: Навигация и общее
    static var library: String { String(localized: "Library") }
    static var feed: String { String(localized: "Feed") }
    static var favorites: String { String(localized: "Favorites") }
    static var settings: String { String(localized: "Settings") }
    static var search: String { String(localized: "Search") }
    static var done: String { String(localized: "Done") }
    static var cancel: String { String(localized: "Cancel") }
    static var ok: String { String(localized: "OK") }
    static var error: String { String(localized: "Error") }
    static var retry: String { String(localized: "Retry") }
    static var close: String { String(localized: "Close") }
    static var back: String { String(localized: "back") }

    // MARK: Поиск
    static var searchPlaceholder: String { String(localized: "searchPlaceholder") }
    static var searchNothing: String { String(localized: "searchNothing") }
    static var searchNothingDescription: String {
        String(localized: "searchNothingDescription")
    }

    // MARK: Библиотека
    static var albums: String { String(localized: "Albums") }
    static var artists: String { String(localized: "Artists") }
    static var years: String { String(localized: "Years") }
    static var genres: String { String(localized: "Genres") }
    static var noAlbums: String { String(localized: "No Albums") }
    static var noAlbumsDescription: String {
        String(localized: "Add music to your server and it will appear here.")
    }
    static var noArtists: String { String(localized: "No Artists") }
    static var noArtistsDescription: String {
        String(localized: "Artists appear here once your library has tracks.")
    }
    static var noResults: String { String(localized: "No Results") }
    static var noResultsDescription: String {
        String(localized: "Try a different search query.")
    }
    static func tracksCount(_ count: Int) -> String {
        String(format: String(localized: "%d tracks"), Int32(count))
    }

    // MARK: Альбом
    static var tracksSection: String { String(localized: "Tracks") }
    static var noTracks: String { String(localized: "No Tracks") }
    static var noTracksDescription: String {
        String(localized: "This album has no tracks yet.")
    }

    // MARK: Плеер
    static var pause: String { String(localized: "Pause") }
    static var play: String { String(localized: "Play") }
    static var queue: String { String(localized: "Queue") }
    static var nowPlaying: String { String(localized: "Now Playing") }
    static var upNext: String { String(localized: "Up Next") }
    static var nothingPlaying: String { String(localized: "Nothing Playing") }
    static var playbackError: String { String(localized: "Playback Error") }
    static var elapsedTime: String { String(localized: "Elapsed time") }
    static var remainingTime: String { String(localized: "Remaining time") }

    // MARK: Подключение
    static var connection: String { String(localized: "Connection") }
    static var serverAddress: String { String(localized: "Server Address") }
    static var serverAddressPlaceholder: String { String(localized: "http://192.168.1.10:18080") }
    static var token: String { String(localized: "Token") }
    static var tokenPlaceholder: String { String(localized: "musicbox-dev") }
    static var saveAndCheck: String { String(localized: "Save and Check") }
    static var checking: String { String(localized: "Checking…") }
    static var invalidURL: String { String(localized: "Enter a valid server address.") }
    static var connectFailed: String { String(localized: "Could not connect to the server.") }

    // MARK: Авторизация владельца (AUTH-7 / UIX-12)
    static var accountSection: String { String(localized: "accountSection") }
    static var username: String { String(localized: "username") }
    static var password: String { String(localized: "password") }
    static var login: String { String(localized: "login") }
    static var loggingIn: String { String(localized: "loggingIn") }
    static var loginFailed: String { String(localized: "loginFailed") }
    static var authNotConfigured: String { String(localized: "authNotConfigured") }
    static var passwordPolicy: String { String(localized: "passwordPolicy") }
    static var sessionExpired: String { String(localized: "sessionExpired") }
    static var changePassword: String { String(localized: "changePassword") }
    static var logout: String { String(localized: "logout") }
    static var security: String { String(localized: "security") }
    static var logoutSection: String { String(localized: "logoutSection") }
    static var currentPassword: String { String(localized: "currentPassword") }
    static var newPassword: String { String(localized: "newPassword") }
    static var repeatPassword: String { String(localized: "repeatPassword") }
    static var change: String { String(localized: "change") }

    // MARK: Настройки / Сервер
    static var connectToServer: String { String(localized: "Connect to Server") }
    static var bridges: String { String(localized: "Bridges") }
    static var telegram: String { String(localized: "Telegram") }
    static var xmpp: String { String(localized: "XMPP") }
    static var profile: String { String(localized: "Profile") }
    static var addons: String { String(localized: "Add-ons") }
    static var extensions: String { String(localized: "Extensions") }
    static var addMusic: String { String(localized: "Add Music") }
    static var getTracks: String { String(localized: "Get Tracks from Elsewhere") }
    static var serverSection: String { String(localized: "Server") }
    static var connectionSection: String { String(localized: "Connection") }

    // MARK: Аддоны
    static var noAddons: String { String(localized: "No Add-ons") }
    static var noAddonsDescription: String {
        String(localized: "No content providers are installed on the server.")
    }
    static var enabled: String { String(localized: "Enabled") }
    static var disabled: String { String(localized: "Disabled") }

    // MARK: Избранное
    static var noFavorites: String { String(localized: "noFavorites") }
    static var noFavoritesDescription: String { String(localized: "noFavoritesDescription") }
    static var noFavoriteTracks: String { String(localized: "No Favorite Tracks") }
    static var noFavoriteTracksDescription: String {
        String(localized: "Mark tracks with a heart to see them here.")
    }
    static var noFavoriteAlbums: String { String(localized: "No Favorite Albums") }
    static var noFavoriteAlbumsDescription: String {
        String(localized: "Mark albums with a heart to see them here.")
    }
    static var noFavoritePlaylists: String { String(localized: "No Favorite Playlists") }
    static var noFavoritePlaylistsDescription: String {
        String(localized: "Mark playlists with a heart to see them here.")
    }
    // BUG-12: короткие подписи заглушек нижней половины витрины (UIX-4-4).
    static var noFavoriteAlbumsShort: String { String(localized: "noFavoriteAlbumsShort") }
    static var noFavoritePlaylistsShort: String { String(localized: "noFavoritePlaylistsShort") }
    static var removeFromFavorites: String { String(localized: "Remove from Favorites") }
    static var addToFavorites: String { String(localized: "Add to Favorites") }
    static var favoritesUpdateFailed: String { String(localized: "favorites.updateFailed") }

    // MARK: Лента
    static var recentlyPlayed: String { String(localized: "Recently Played") }
    static var recommendations: String { String(localized: "Recommendations") }
    static var feedEmpty: String { String(localized: "Feed is Empty") }
    static var feedEmptyDescription: String {
        String(localized: "Recently played tracks and recommendations will appear here.")
    }
    static var trackNotFound: String { String(localized: "trackNotFound") }

    // MARK: Плейлисты
    static var playlists: String { String(localized: "Playlists") }
    static var noPlaylists: String { String(localized: "No Playlists") }
    static var noPlaylistsDescription: String {
        String(localized: "Create playlists on the server to see them here.")
    }

    // MARK: Импорт
    static var chooseFiles: String { String(localized: "Choose Files") }
    static var importTitle: String { String(localized: "Import") }
    static var uploadingSection: String { String(localized: "Uploading") }
    static var imported: String { String(localized: "Imported") }
    static var importFailed: String { String(localized: "Import failed.") }
    static var chooseFailed: String { String(localized: "Could not choose files.") }
    static var serverImportFailed: String { String(localized: "The server could not import the file.") }
    static var importTimedOut: String { String(localized: "Import timed out.") }

    // MARK: Профиль
    static var displayName: String { String(localized: "Display Name") }
    static var save: String { String(localized: "Save") }
    static var saving: String { String(localized: "Saving…") }
    static var saved: String { String(localized: "Saved") }
    static var owner: String { String(localized: "Owner") }
    static var account: String { String(localized: "Account") }
    static var instance: String { String(localized: "Instance") }
    static var profileLoadFailed: String { String(localized: "Could not load profile.") }
    static var appearance: String { String(localized: "appearance") }
    static var appearanceAuto: String { String(localized: "appearance.auto") }
    static var appearanceLight: String { String(localized: "appearance.light") }
    static var appearanceDark: String { String(localized: "appearance.dark") }

    // MARK: Меню трека (UIX-10)
    static var trackInfo: String { String(localized: "trackInfo") }
    static var goToAlbum: String { String(localized: "goToAlbum") }
    static var goToArtist: String { String(localized: "goToArtist") }
    static var playNext: String { String(localized: "playNext") }
    static var addToPlaylist: String { String(localized: "addToPlaylist") }
    static var more: String { String(localized: "more") }
    static var albumNotFound: String { String(localized: "albumNotFound") }
    static var trackTitle: String { String(localized: "track.title") }
    static var trackArtist: String { String(localized: "track.artist") }
    static var trackAlbum: String { String(localized: "track.album") }
    static var trackDuration: String { String(localized: "track.duration") }
    static var trackFormat: String { String(localized: "track.format") }

    // MARK: Плейлисты: создание/добавление (UIX-9-4 / UIX-10-3)
    static var newPlaylist: String { String(localized: "newPlaylist") }
    static var playlistName: String { String(localized: "playlistName") }
    static var playlistDescription: String { String(localized: "playlistDescription") }
    static var playlistCreate: String { String(localized: "playlistCreate") }
    static var playlistCreated: String { String(localized: "playlistCreated") }
    static var noPlaylistsToAdd: String { String(localized: "noPlaylistsToAdd") }
    static var willPlayNext: String { String(localized: "willPlayNext") }
    static func addedToPlaylist(_ name: String) -> String {
        String(format: String(localized: "addedToPlaylist"), name)
    }

    // MARK: Ошибки
    static var errorGeneric: String { String(localized: "Something went wrong.") }
    static var errorNoConnection: String { String(localized: "error.noConnection") }
    static var errorServer: String { String(localized: "error.server") }
    static var errorTimeout: String { String(localized: "error.timeout") }
    static var errorInternal: String { String(localized: "error.internal") }
    static var errorInvalidArg: String { String(localized: "error.invalidArg") }
    static var errorRetry: String { String(localized: "error.retry") }
    static var errorClose: String { String(localized: "error.close") }

    // MARK: Настройки: квоты/паки
    static var quotas: String { String(localized: "Quotas") }
    static var packs: String { String(localized: "Packs") }
    static var noQuotas: String { String(localized: "No Quotas") }
    static var noQuotasDescription: String {
        String(localized: "No storage quotas are configured.")
    }
    static var noPacks: String { String(localized: "No Packs") }
    static var noPacksDescription: String {
        String(localized: "No client packs are installed.")
    }

    // MARK: Аддоны: formSchema
    static var config: String { String(localized: "Config") }
    static var configSchema: String { String(localized: "Config Schema") }
    static var configSchemaDescription: String {
        String(localized: "Provider configuration schema (formSchema).")
    }

    // MARK: Плеер: тексты и навигация
    static var lyrics: String { String(localized: "Lyrics") }
    static var noLyrics: String { String(localized: "No Lyrics") }
    static var next: String { String(localized: "Next") }
    static var previous: String { String(localized: "Previous") }

    // MARK: Логи (LOG-6)
    static var logs: String { String(localized: "logs") }
    static var logCopy: String { String(localized: "logCopy") }
    static var logCopied: String { String(localized: "logCopied") }
    static var logClear: String { String(localized: "logClear") }
    static var logsEmpty: String { String(localized: "logsEmpty") }

    /// Человекочитаемое сообщение по коду ошибки mbcore / NSError.
    static func message(for error: Error) -> String {
        if let mb = error as? MBCoreError {
            switch mb.code {
            case MBCORE_ERR_TRANSPORT:
                // BUG-1: подстрока timeout в тексте транспортной ошибки → error.timeout.
                return mb.message.contains("timeout") ? errorTimeout : errorNoConnection
            case MBCORE_ERR_HTTP:
                return mb.message.isEmpty ? errorServer : mb.message
            case MBCORE_ERR_INTERNAL: return errorInternal
            case MBCORE_ERR_INVALID_ARG: return errorInvalidArg
            default: return errorGeneric
            }
        }
        return errorGeneric
    }
}
