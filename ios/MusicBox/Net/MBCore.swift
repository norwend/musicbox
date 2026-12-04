import Foundation

struct MBCoreError: LocalizedError {
    let message: String
    let code: Int32
    var errorDescription: String? { message }
}

/// Обёртка над C-API mbcore (core/include/mbcore/capi.h).
/// Бизнес-логика — в C++ ядре; здесь только вызовы и декодирование JSON.
final class CoreClient: @unchecked Sendable {
    private let handle: OpaquePointer?

    init(baseURL: String, token: String) {
        handle = mbcoreClientCreate(baseURL, token)
    }

    deinit {
        if let handle { mbcoreClientDestroy(handle) }
    }

    func albums(sort: String = "year") throws -> [Album] {
        let data = try json { json, error in
            mbcoreAlbums(handle, sort, json, error)
        }
        return try JSONDecoder().decode(Items<Album>.self, from: data).items
    }

    func album(id: Int64) throws -> AlbumDetail {
        let data = try json { json, error in
            mbcoreAlbum(handle, id, json, error)
        }
        return try JSONDecoder().decode(AlbumDetail.self, from: data)
    }

    func artists() throws -> [Artist] {
        let data = try json { json, error in
            mbcoreArtists(handle, json, error)
        }
        return try JSONDecoder().decode(Items<Artist>.self, from: data).items
    }

    func search(_ query: String) throws -> [Track] {
        let data = try json { json, error in
            mbcoreSearch(handle, query, json, error)
        }
        return try JSONDecoder().decode(Items<Track>.self, from: data).items
    }

    func streamUrl(trackId: Int64) throws -> URL {
        guard handle != nil else { throw MBCoreError(message: "mbcore client not initialized", code: -1) }
        var urlPointer: UnsafeMutablePointer<CChar>?
        var errorPointer: UnsafeMutablePointer<CChar>?
        defer {
            if let urlPointer { mbFree(urlPointer) }
            if let errorPointer { mbFree(errorPointer) }
        }
        let code = mbcoreStreamUrl(handle, trackId, &urlPointer, &errorPointer)
        guard code == MBCORE_OK,
              let urlPointer,
              let url = URL(string: String(cString: urlPointer)) else {
            throw MBCoreError(
                message: errorPointer.map { String(cString: $0) } ?? "mbcore error \(code)",
                code: code)
        }
        return url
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
}
