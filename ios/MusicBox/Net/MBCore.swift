import Foundation

struct MBCoreError: LocalizedError {
    let message: String
    let code: Int32
    var errorDescription: String? { message }
}

/// Обёртка над C-API mbcore (core/include/mbcore/capi.h).
/// Бизнес-логика — в C++ ядре; здесь только вызовы и декодирование JSON.
final class MBCoreClient: @unchecked Sendable {
    private let handle: OpaquePointer?

    init(baseURL: String, token: String) {
        handle = mbcore_client_create(baseURL, token)
    }

    deinit {
        if let handle { mbcore_client_destroy(handle) }
    }

    func albums(sort: String = "year") throws -> [Album] {
        let data = try json { json, error in
            mbcore_albums(handle, sort, json, error)
        }
        return try JSONDecoder().decode(Items<Album>.self, from: data).items
    }

    func album(id: Int64) throws -> AlbumDetail {
        let data = try json { json, error in
            mbcore_album(handle, id, json, error)
        }
        return try JSONDecoder().decode(AlbumDetail.self, from: data)
    }

    func artists() throws -> [Artist] {
        let data = try json { json, error in
            mbcore_artists(handle, json, error)
        }
        return try JSONDecoder().decode(Items<Artist>.self, from: data).items
    }

    func search(_ query: String) throws -> [Track] {
        let data = try json { json, error in
            mbcore_search(handle, query, json, error)
        }
        return try JSONDecoder().decode(Items<Track>.self, from: data).items
    }

    func streamURL(trackID: Int64) throws -> URL {
        guard let handle else { throw MBCoreError(message: "mbcore client not initialized", code: -1) }
        var urlPointer: UnsafeMutablePointer<CChar>?
        var errorPointer: UnsafeMutablePointer<CChar>?
        defer {
            if let urlPointer { mb_free(urlPointer) }
            if let errorPointer { mb_free(errorPointer) }
        }
        let code = mbcore_stream_url(handle, trackID, &urlPointer, &errorPointer)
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
        guard let handle else { throw MBCoreError(message: "mbcore client not initialized", code: -1) }
        var jsonPointer: UnsafeMutablePointer<CChar>?
        var errorPointer: UnsafeMutablePointer<CChar>?
        defer {
            if let jsonPointer { mb_free(jsonPointer) }
            if let errorPointer { mb_free(errorPointer) }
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
