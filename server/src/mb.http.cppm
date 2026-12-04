/* mb.http.cppm — интерфейс HTTP-модуля (REST API и Range-стриминг).
 *
 * Реализация — в mb.http_impl.cpp (implementation unit), чтобы boost-типы
 * не пересекали границу модуля.
 */
export module mb.http;

export import std;
import mb.core;
import mb.db;
import mb.plugins;

export namespace mb {
void run_http_server(const config& cfg, db& database, plugin_host& plugins);
}
