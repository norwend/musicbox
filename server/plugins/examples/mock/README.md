# Пример: mock-аддон на C++23 с модулями

Показывает, как устроен аддон MusicBox ([docs/addons.md](../../../../docs/addons.md) §4 и
§4-DX, [ADR-0005](../../../../docs/decisions/0005-addon-abi-and-contracts.md)): автор пишет
**один класс** на эргономичном `mb.kit`, а ABI-граница, исключения, владение памятью и
сборка модулей скрыты в SDK (`../../sdk`).

## Что демонстрирует

1. **Аддон = класс**: `src/mock_addon.cpp` — класс `mock_addon : public mb::addon` с
   переопределениями `id()`, `manifest()`, `metadata_search()`, `import_submit()`; помощники
   `log()/emit()/param()`. Всё на `std::string`, исключения можно бросать — их поймает мост.
2. **Точка входа — три строки**: `mb_plugin_entry()` возвращает `mb::bridge<mock_addon>::vtable()`.
3. **SDK как обычные модули**: `../../sdk/mb.plugin.cppm` (ABI) и `../../sdk/mb.kit.cppm`
   (эргономика, реэкспортирует ABI и `std` — аддону хватает одного `import mb.kit;`).
4. **Локальные тесты**: `make test` гоняет `tests.txt` через харнесс SDK (`sdk/host/mb_harness.cpp`):
   строки `<op> TAB <args JSON> TAB <ожидаемая подстрока>`.

## Сборка и тесты

```sh
make            # соберёт std.o (из bits/std.cc), SDK-модули, аддон, хост и харнесс
make run        # демо через dlopen
make test       # 3 декларативных теста
```

CMake (≥ 4 — авто-`import std;` с GCC 16):

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/mb_host_demo ./build/libmock_addon.so
./build/mb_harness ./build/libmock_addon.so tests.txt
```

Проверено: GCC 16.2 (Makefile) и CMake 4.5 + Ninja.

## Файлы

| Файл | Роль |
|---|---|
| `src/mock_addon.cpp` | аддон: класс на `mb.kit` + точка входа |
| `host/mb_host_demo.cpp` | мини-«ядро» на голом ABI (`import mb.plugin;` + `dlopen`) |
| `tests.txt` | декларативные тесты для харнесса |
| `Makefile`, `CMakeLists.txt` | две сборки |

SDK живёт в [`../../sdk`](../../sdk/mb.plugin.cppm): ABI-модуль, `mb.kit`, харнесс.

## Создание нового аддона

Вместо копирования этого примера — скаффолдер:

```sh
server/plugins/mb-addon.sh new my-source      # каркас: src/addon.cpp, Makefile, tests.txt
server/plugins/mb-addon.sh build my-source    # собрать
server/plugins/mb-addon.sh test my-source     # локальные тесты
```

## Заметки

- Здесь только подмножество SDK из `docs/addons.md` §4: `metadata_search` и `import_submit`
  (полная версия добавит `http_get`, `import_fetch`, `scrobble`, `recommend`).
- Глобальные C-имена вроде `stderr` модуль `std` не экспортирует — в хосте используется
  `std::cerr` (всё из `<iostream>` через `import std;` доступно).
- `runtime: "shared"` — аддон загружается в процесс ядра (`dlopen`); для тяжёлых/опасных
  зависимостей предусмотрен `runtime: "process"` (TDLib уже живёт отдельным процессом).
- Сборка в реальном проекте — тем же Nix-тулчейном, что и ядро (ABI-совместимость).
