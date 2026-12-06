/* mb.json.cppm — JSON для аддонов: nlohmann::json за модульной границей SDK.
 *
 * Автор аддона не пишет `#include <nlohmann/json.hpp>`: имя `json` приходит из
 * `mb.kit` (он делает `export import mb.json;`). Заголовок nlohmann — обычный
 * текстовый, поэтому единственный `#include` SDK живёт в GMF (`module;`), а сам
 * nlohmann остаётся снаружи модульного интерфейса (docs/specs/modules.md MOD-2-1).
 */
module;

#include <nlohmann/json.hpp>

export module mb.json;

export using nlohmann::json;
