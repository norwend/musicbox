/* mb_kit_entry.h — единственная строка автора аддона для C-ABI: MB_PLUGIN(Class).
 *
 * Макросы через модули не экспортируются (препроцессор работает до модулей),
 * поэтому точка входа живёт в заголовке:
 *   основной вариант  — header unit: `import <mb_kit_entry.h>;` (см. ADR-0013);
 *   fallback          — `#include <mb_kit_entry.h>` РОВНО в GMF модуля примера.
 *
 * Автор пишет класс и одну строку:
 *     MB_PLUGIN(MyAddon);
 * — без extern "C", без MbPluginV1, без атрибутов видимости. Символ mbPluginEntry
 * остаётся экспортируемым (загрузчик ядра ищет символ mbPluginEntry): C-линковка + default visibility
 * выдаются макросом. MbPluginV1 и Mb::Bridge видны из `import mb.kit;`.
 */
#ifndef MB_KIT_ENTRY_H
#define MB_KIT_ENTRY_H

#define MB_PLUGIN(AddonClass)                                                     \
    extern "C" __attribute__((visibility("default")))                             \
    const MbPluginV1* mbPluginEntry() { return Mb::Bridge<AddonClass>::vtable(); }

#endif  // MB_KIT_ENTRY_H
