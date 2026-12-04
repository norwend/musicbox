/* mb.plugin.cppm — модульный фасад SDK (ADR-0010: module-first).
 *
 * Паттерн: C-заголовок — единственный источник ABI; модуль — тонкая обёртка,
 * реэкспортирующая C-сущности. Аддон пишет `import mb.plugin;` и работает
 * с типами как с обычными C++-сущностями, при этом граница остаётся extern "C".
 */
module;

#include "mb_plugin.h"

export module mb.plugin;

export {
    using ::mb_ctx_v1;
    using ::mb_plugin_v1;
    using ::mb_plugin_entry_fn;
    using ::mb_plugin_entry;
}
