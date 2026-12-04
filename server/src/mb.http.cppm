/* mb.http.cppm — интерфейс HTTP-модуля (REST API и Range-стриминг).
 *
 * Реализация — в mb.http_impl.cpp (implementation unit), чтобы boost-типы
 * не пересекали границу модуля.
 */
export module mb.http;

export import std;
import mb.core;
import mb.Db;
import mb.plugins;

export namespace Mb {
void runHttpServer(const Config& cfg, Db& database, PluginHost& plugins);
}
