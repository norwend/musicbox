/* mb.federation.cppm — ActivityPub: документы идентичности инстанса.
 *
 * Только «витрина» федерации (без Bearer-токена): WebFinger, Actor, NodeInfo 2.1.
 * Подписи (HTTP Signatures), inbox/outbox и активность Listen — следующие инкременты;
 * URL-схема соответствует docs/federation.md §5/§7:
 *   https://<host>/federation/actors/<actor>
 *   https://<host>/federation/inbox            (shared inbox)
 */
export module mb.federation;

export import std;

export namespace Mb {

struct FederationConfig {
    std::string instance_host;      // host[:port], напр. music.alice.example
    std::string actor_name{"me"};   // локальный актор (владелец)
    std::string public_url;         // https://music.alice.example
    std::string public_key_pem;     // PEM публичного ключа актора (для actorDocument)
    bool enabled{false};
};

struct FederationIdentity {
    std::string private_pem;
    std::string public_pem;
};

// RSA-2048: загружает key.pem/pub.pem из каталога или создаёт их (private — 0600).
FederationIdentity loadOrCreateIdentity(const std::filesystem::path& dir);

std::string sha256Base64(const std::string& data);

struct SignedHeaders {
    std::string date;
    std::string digest;
    std::string signature;
};

// draft-cavage HTTP Signatures: (request-target) host date digest, rsa-sha256.
SignedHeaders signRequest(const FederationIdentity& identity, const std::string& key_id,
                          const std::string& method, const std::string& target,
                          const std::string& host, const std::string& body);

std::optional<std::string> signatureKeyId(const std::string& signature_header);

struct SignatureCheck {
    bool valid{false};
    std::string reason;
    std::string key_id;
};

SignatureCheck verifyRequest(const std::string& public_pem, const std::string& signature_header,
                             const std::string& digest_header, const std::string& method,
                             const std::string& target, const std::string& host,
                             const std::string& date, const std::string& body);

// Доставка подписанной активности в inbox (POST); true при 2xx.
bool deliverActivity(const FederationIdentity& identity, const std::string& key_id,
                     const std::string& inbox_url, const std::string& payload,
                     std::string* error = nullptr);

// Свежесть HTTP-date (окно ±max_skew_seconds) — защита от replay.
bool isDateFresh(const std::string& http_date, int max_skew_seconds = 60);

// JSON или пустая строка (неизвестный resource/актор).
std::string webfinger(const FederationConfig& cfg, const std::string& resource);
std::string actorDocument(const FederationConfig& cfg);
std::string nodeinfoDiscovery(const FederationConfig& cfg);
std::string nodeinfoDocument(const FederationConfig& cfg, int albums, int tracks);

}  // namespace Mb
