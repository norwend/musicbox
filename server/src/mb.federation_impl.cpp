/* mb.federation_impl.cpp — сборка ActivityPub-документов (JSON-LD). */
module;

#include <nlohmann/json.hpp>

module mb.federation;

import std;
import mb.core;

namespace {

using nlohmann::json;

std::string actorUrl(const Mb::FederationConfig& cfg) {
    return cfg.public_url + "/federation/actors/" + cfg.actor_name;
}

bool matchesActor(const Mb::FederationConfig& cfg, const std::string& resource) {
    // acct:me@music.example.test (и acct:me@host:port)
    const std::string acct = "acct:";
    if (resource.rfind(acct, 0) != 0) return false;
    const auto body = resource.substr(acct.size());
    const auto at = body.find('@');
    if (at == std::string::npos) return false;
    return body.substr(0, at) == cfg.actor_name && body.substr(at + 1) == cfg.instance_host;
}

}  // namespace

std::string Mb::webfinger(const FederationConfig& cfg, const std::string& resource) {
    if (!matchesActor(cfg, resource)) return {};

    json document;
    document["subject"] = "acct:" + cfg.actor_name + "@" + cfg.instance_host;
    document["aliases"] = json::array({actorUrl(cfg)});

    json self_link;
    self_link["rel"] = "self";
    self_link["type"] = "application/activity+json";
    self_link["href"] = actorUrl(cfg);

    json page_link;
    page_link["rel"] = "http://webfinger.net/rel/profile-page";
    page_link["type"] = "text/html";
    page_link["href"] = cfg.public_url + "/";

    document["links"] = json::array({self_link, page_link});
    return document.dump();
}

std::string Mb::actorDocument(const FederationConfig& cfg) {
    const std::string id = actorUrl(cfg);

    json document;
    document["@context"] =
        json::array({"https://www.w3.org/ns/activitystreams", "https://w3id.org/security/v1"});
    document["id"] = id;
    document["type"] = "Person";
    document["preferredUsername"] = cfg.actor_name;
    document["name"] = cfg.actor_name;
    document["inbox"] = id + "/inbox";
    document["outbox"] = id + "/outbox";
    document["followers"] = id + "/followers";
    document["following"] = id + "/following";
    document["endpoints"]["sharedInbox"] = cfg.public_url + "/federation/inbox";

    // Ключ появится вместе с HTTP Signatures (следующий инкремент федерации).
    document["publicKey"]["id"] = id + "#main-key";
    document["publicKey"]["owner"] = id;
    document["publicKey"]["publicKeyPem"] = "";
    return document.dump();
}

std::string Mb::nodeinfoDiscovery(const FederationConfig& cfg) {
    json link;
    link["rel"] = "http://nodeinfo.diaspora.software/ns/schema/2.1";
    link["href"] = cfg.public_url + "/nodeinfo/2.1";

    json document;
    document["links"] = json::array({link});
    return document.dump();
}

std::string Mb::nodeinfoDocument(const FederationConfig& cfg, int albums, int tracks) {
    json document;
    document["version"] = "2.1";
    document["software"]["name"] = "musicbox";
    document["software"]["version"] = Mb::version;
    document["protocols"] = json::array({"activitypub"});
    document["services"]["inbound"] = json::array();
    document["services"]["outbound"] = json::array();
    document["openRegistrations"] = false;
    document["usage"]["users"]["total"] = 1;
    document["usage"]["users"]["activeMonth"] = 1;
    document["usage"]["users"]["activeHalfyear"] = 1;
    document["usage"]["localPosts"] = tracks;
    document["usage"]["localComments"] = 0;
    document["metadata"]["instance"] = "personal";
    document["metadata"]["albums"] = albums;
    document["metadata"]["actor"] = cfg.actor_name;
    return document.dump();
}
