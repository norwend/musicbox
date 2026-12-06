/* mb.delivery_impl.cpp — воркер очереди доставки + HTTP POST активностей. */
module mb.delivery:impl;
import mb.delivery;

import std;
import mb.db;
import mb.federation;
import mb.net;

namespace {

struct UrlParts {
    std::string host;
    std::string target;
};

UrlParts splitUrl(const std::string& url) {
    UrlParts parts;
    const auto scheme = url.find("://");
    std::string rest = scheme == std::string::npos ? url : url.substr(scheme + 3);
    const auto slash = rest.find('/');
    if (slash == std::string::npos) {
        parts.host = rest;
        parts.target = "/";
    } else {
        parts.host = rest.substr(0, slash);
        parts.target = rest.substr(slash);
    }
    return parts;
}

}  // namespace

bool Mb::deliverActivity(const Mb::FederationIdentity& identity, const std::string& key_id,
                         const std::string& inbox_url, const std::string& payload,
                         std::string* error) {
    const auto parts = splitUrl(inbox_url);
    try {
        const auto signed_headers =
            Mb::signRequest(identity, key_id, "POST", parts.target, parts.host, payload);
        const auto response = Mb::httpPost(
            inbox_url, payload,
            {{"Date", signed_headers.date}, {"Digest", signed_headers.digest},
             {"Signature", signed_headers.signature}});
        if (response.status >= 200 && response.status < 300) return true;
        if (error) *error = "inbox responded with status " + std::to_string(response.status);
    } catch (const std::exception& e) {
        if (error) *error = e.what();
    }
    return false;
}

void Mb::enqueueToFollowers(Mb::Db& db, const std::string& payload) {
    for (const auto& [actor, inbox] : db.approvedFollowerInboxes()) {
        (void)actor;
        db.enqueueDelivery(inbox, payload);
    }
}

void Mb::startDeliveryWorker(Mb::Db& db, const Mb::Config& cfg) {
    const Mb::FederationIdentity identity{cfg.federation_private_key_pem,
                                          cfg.federation_public_key_pem};
    const std::string key_id = cfg.public_url + "/federation/actors/" + cfg.actor_name + "#main-key";
    std::thread([&db, identity, key_id]() {
        while (true) {
            try {
                const auto delivery = db.claimDelivery();
                if (!delivery) {
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                    continue;
                }
                std::string error;
                if (Mb::deliverActivity(identity, key_id, delivery->inbox, delivery->payload,
                                        &error)) {
                    db.finishDelivery(delivery->id);
                } else {
                    std::cerr << "[delivery] to " << delivery->inbox << " failed: " << error << '\n';
                    db.failDelivery(delivery->id, error);
                }
            } catch (const std::exception& e) {
                std::cerr << "[delivery] worker error: " << e.what() << '\n';
                std::this_thread::sleep_for(std::chrono::seconds(1));
            } catch (...) {
                std::cerr << "[delivery] worker error: unknown\n";
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        }
    }).detach();
}
