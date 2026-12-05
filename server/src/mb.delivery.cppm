/* mb.delivery.cppm — персистентная очередь доставки активностей (воркер + ретраи). */
export module mb.delivery;

export import std;
import mb.core;
import mb.db;
import mb.federation;
import mb.net;

export namespace Mb {

// Кладёт активность в очередь всем одобренным подписчикам (блок-лист учитывается в Db).
void enqueueToFollowers(Db& db, const std::string& payload);

// Подписывает активность (mb.federation) и POST-ит её через mb.net. Это
// core-адаптер доставки: mb.federation оставляет только подписи.
bool deliverActivity(const FederationIdentity& identity, const std::string& key_id,
                     const std::string& inbox_url, const std::string& payload,
                     std::string* error = nullptr);

// Фоновый воркер: раз в секунду берёт следующую доставку и подписанно POST-ит её.
void startDeliveryWorker(Db& db, const Config& cfg);

}  // namespace Mb
