/* mb_export.h — только экспортные макросы ABI.
 *
 * Вынесено из mb_plugin.h намеренно: макросы не пересекают границу модулей
 * (они не сущности C++), поэтому аддон подключает этот файл напрямую,
 * а типы ABI получает через `import mb.plugin;`.
 */
#pragma once

#if defined(_WIN32)
#  define MB_PLUGIN_EXPORT __declspec(dllexport)
#else
#  define MB_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif
