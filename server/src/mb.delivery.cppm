/* mb.delivery.cppm — персистентная очередь доставки активностей (воркер + ретраи). */
export module mb.delivery;

export import std;
import mb.core;
import mb.db;
import mb.federation;

export namespace Mb {

// Кладёт активность в очередь всем одобренным подписчикам (блок-лист учитывается в Db).
void enqueueToFollowers(Db& db, const std::string& payload);

// Фоновый воркер: раз в секунду берёт следующую доставку и подписанно POST-ит её.
void startDeliveryWorker(Db& db, const Config& cfg);

}  // namespace Mb
