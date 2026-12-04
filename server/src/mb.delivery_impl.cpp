/* mb.delivery_impl.cpp — воркер очереди доставки. */
module mb.delivery;

import std;
import mb.db;
import mb.federation;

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
            const auto delivery = db.claimDelivery();
            if (!delivery) {
                std::this_thread::sleep_for(std::chrono::seconds(1));
                continue;
            }
            std::string error;
            if (Mb::deliverActivity(identity, key_id, delivery->inbox, delivery->payload, &error)) {
                db.finishDelivery(delivery->id);
            } else {
                std::cerr << "[delivery] to " << delivery->inbox << " failed: " << error << '\n';
                db.failDelivery(delivery->id, error);
            }
        }
    }).detach();
}
