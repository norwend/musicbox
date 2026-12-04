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
    bool enabled{false};
};

// JSON или пустая строка (неизвестный resource/актор).
std::string webfinger(const FederationConfig& cfg, const std::string& resource);
std::string actorDocument(const FederationConfig& cfg);
std::string nodeinfoDiscovery(const FederationConfig& cfg);
std::string nodeinfoDocument(const FederationConfig& cfg, int albums, int tracks);

}  // namespace Mb
