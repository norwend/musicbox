# Пример: mock-аддон на C++23 с модулями

Показывает, как устроен аддон MusicBox ([docs/addons.md](../../../../docs/addons.md) §4,
[ADR-0005](../../../../docs/decisions/0005-addon-abi-and-contracts.md)):
реализация — обычный C++23 с `import mb.plugin;`, граница с ядром — `extern "C"`.

## Что демонстрирует

1. **C-ABI граница**: `include/mb_plugin.h` — структуры `mb_ctx_v1`/`mb_plugin_v1` и точка
   входа `mb_plugin_entry()`. Через границу не ходят STL и исключения; строки — `char*`,
   освобождает вызывающий (`free`).
2. **Модульный фасад SDK**: `include/mb.plugin.cppm` — `export module mb.plugin;`, который
   реэкспортирует сущности из C-заголовка (`module; #include "mb_plugin.h"` + `export using`).
   Аддон пишет `import mb.plugin;` — и пользуется типами как обычными C++-сущностями.
3. **Макросы не пересекают модули**: `MB_PLUGIN_EXPORT` вынесен в отдельный
   `include/mb_export.h`; аддон подключает его напрямую, типы берёт из модуля. Двойного
   определения типов не возникает.

## Сборка

Через скрипт (GCC ≥ 15 / Clang ≥ 19, C++23-модули):

```sh
./build.sh
```

Или через CMake (CMake ≥ 3.28, для GCC добавляется `-fmodules`):

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/mb_host_demo ./build/libmock_addon.so
```

Проверено: GCC 16.2 (`-fmodules`), CMake 4.5 + Ninja.

## Файлы

| Файл | Роль |
|---|---|
| `include/mb_plugin.h` | C-ABI: контекст, vtable операций, точка входа |
| `include/mb_export.h` | только экспортные макросы (их модули не отдают) |
| `include/mb.plugin.cppm` | `export module mb.plugin;` — фасад SDK |
| `src/mock_addon.cpp` | аддон: манифест, `metadata_search`, `import_submit` |
| `host/mb_host_demo.cpp` | мини-«ядро»: `dlopen`/`dlsym`, вызов операций через vtable |
| `build.sh`, `CMakeLists.txt` | две сборки |

## Заметки

- Здесь только подмножество SDK из `docs/addons.md` §4: `metadata_search` и `import_submit`
  (полная версия добавит `http_get`, `json_emit`, `import_fetch`, `scrobble`, `recommend`).
- `runtime: "shared"` — аддон загружается в процесс ядра (`dlopen`); для тяжёлых/опасных
  зависимостей предусмотрен `runtime: "process"` (TDLib уже живёт отдельным процессом).
- Сборка в реальном проекте — тем же Nix-тулчейном, что и ядро (ABI-совместимость).
