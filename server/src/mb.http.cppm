/* mb.http.cppm — интерфейс HTTP-модуля (REST API и Range-стриминг).
 *
 * Публичный контракт — только Mb::runHttpServer; реализации групп маршрутов и
 * общие помощники живут в партиции mb.http:shared и implementation units, чтобы
 * boost-типы не пересекали границу модуля.
 */
export module mb.http;

export import std;
import mb.core;
import mb.db;
import mb.plugins;
import mb.jobs;

export namespace Mb {
void runHttpServer(const Config& cfg, Db& database, PluginHost& plugins, JobStore& jobs);
}
