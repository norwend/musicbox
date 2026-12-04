# Пример: mock-аддон на C++23 с модулями

Показывает, как устроен аддон MusicBox ([docs/addons.md](../../../../docs/addons.md) §4,
[ADR-0005](../../../../docs/decisions/0005-addon-abi-and-contracts.md)): SDK — обычный
именованный модуль, реализация аддона — C++23 с `import std;`, граница с ядром — `extern "C"`
только у точки входа.

## Что демонстрирует

1. **SDK как обычный модуль**: `include/mb.plugin.cppm` — `export module mb.plugin;` с
   экспортированными POD-структурами `mb_ctx_v1`/`mb_plugin_v1`, версией `mb_plugin_abi`
   (constexpr) и точкой входа. Никакого C-заголовка, фасада и макросов: сервер живёт на
   Linux, `__attribute__((visibility("default")))` пишется прямо в коде.
2. **C-линковка только у точки входа**: `mb_plugin_entry` объявлена `extern "C"` в модуле и
   так же определена в аддоне — иначе `dlsym` не найдёт символ. Через границу не ходят
   STL-объекты и исключения; память, отданную через `char**`, освобождает вызывающий (`free`).
3. **`import std;` работает**: модуль std собирается из исходников libstdc++
   (`bits/std.cc` — поставляется вместе с GCC) — правило `std.o` в Makefile; CMake ≥ 4 при
   сборке с GCC 16 делает это автоматически (синтетический std-таргет).

## Сборка

Makefile (GCC ≥ 15; Clang ≥ 19 с libc++ — аналогично, std-модуль из libc++):

```sh
make            # соберёт std.o, SDK-модуль, аддон и хост
make run
```

CMake (≥ 4 для авто-`import std;` с GCC 16; ≥ 3.28 для самих модулей):

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/mb_host_demo ./build/libmock_addon.so
```

Проверено: GCC 16.2 (Makefile) и CMake 4.5 + Ninja.

## Файлы

| Файл | Роль |
|---|---|
| `include/mb.plugin.cppm` | SDK: `export module mb.plugin;` |
| `src/mock_addon.cpp` | аддон: `import mb.plugin; import std;` — манифест, `metadata_search`, `import_submit` |
| `host/mb_host_demo.cpp` | мини-«ядро»: `dlopen`/`dlsym`, вызовы через vtable |
| `Makefile`, `CMakeLists.txt` | две сборки |

## Заметки

- Здесь только подмножество SDK из `docs/addons.md` §4: `metadata_search` и `import_submit`
  (полная версия добавит `http_get`, `json_emit`, `import_fetch`, `scrobble`, `recommend`).
- Деталь: глобальные C-имена вроде `stderr` модуль std не экспортирует — в хосте используется
  `std::cerr` (всё, что есть в `<iostream>`, через `import std;` доступно).
- `runtime: "shared"` — аддон загружается в процесс ядра (`dlopen`); для тяжёлых/опасных
  зависимостей предусмотрен `runtime: "process"` (TDLib уже живёт отдельным процессом).
- Сборка в реальном проекте — тем же Nix-тулчейном, что и ядро (ABI-совместимость).
