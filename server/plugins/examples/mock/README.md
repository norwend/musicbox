# Пример: mock-аддон на C++23 с модулями

Показывает, как устроен аддон MusicBox ([docs/addons.md](../../../../docs/addons.md) §4 и
§4-DX, [ADR-0005](../../../../docs/decisions/0005-addon-abi-and-contracts.md)): автор пишет
**один класс** на эргономичном `mb.kit`, а ABI-граница, исключения, владение памятью и
сборка модулей скрыты в SDK (`../../sdk`).

## Что демонстрирует

1. **Аддон = класс**: `src/mb.mock.cppm` — класс `MockAddon : public Mb::Addon` с
   переопределениями `id()`, `manifest()`, `metadataSearch()`, `importSubmit()`; помощники
   `log()/emit()/param()`. Всё на `std::string`, исключения можно бросать — их поймает мост.
2. **Точка входа — одна строка**: `MB_PLUGIN(MockAddon);` (макрос из
   `../../sdk/mb_kit_entry.h`): ни extern-деклараций, ни типов ABI, ни атрибутов.
   Header units CMake 4.5 не поддерживает, поэтому include макроса — ровно в GMF
   модуля (fallback по §MOD-3, ADR-0013).
3. **SDK как обычные модули**: `../../sdk/mb.plugin.cppm` (ABI), `../../sdk/mb.json.cppm`
   (nlohmann за GMF) и `../../sdk/mb.kit.cppm` (эргономика, реэкспортирует ABI, `json`
   и `std` — аддону хватает одного `import mb.kit;`).
4. **Локальные тесты**: харнесс SDK (`sdk/host/mb_harness.cpp`) гоняет `tests.txt`:
   строки `<op> TAB <args JSON> TAB <ожидаемая подстрока>`.

## Сборка и тесты

Единственная сборка — CMake + Ninja (Makefiles удалены, MOD-2):

```sh
cmake -S . -B build -G Ninja
cmake --build build              # SDK-модули, аддон и харнесс
./build/mb_harness ./build/libmock_addon.so tests.txt
```

Проверено: GCC 16.2 + CMake 4.5 + Ninja (`import std;` собирает сам CMake).

## Файлы

| Файл | Роль |
|---|---|
| `src/mb.mock.cppm` | аддон: класс на `mb.kit` + одна строка `MB_PLUGIN(MockAddon)` |
| `tests.txt` | декларативные тесты для харнесса |
| `CMakeLists.txt` | единственная сборка (CMake + Ninja) |

SDK живёт в [`../../sdk`](../../sdk/mb.plugin.cppm): ABI-модуль, `mb.kit`,
`mb_kit_entry.h` (макрос `MB_PLUGIN`), харнесс. `dlopen/dlsym` в репозитории
остаются только в харнессе и в ядре (`server/src/mb.plugins_impl.cpp`).

## Создание нового аддона

Вместо копирования этого примера — скаффолдер:

```sh
server/plugins/mb-addon.sh new my-source      # каркас: src/mb.<name>.cppm, CMakeLists.txt, tests.txt
server/plugins/mb-addon.sh build my-source    # собрать (CMake + Ninja)
server/plugins/mb-addon.sh test my-source     # локальные тесты через mb_harness
```

## Заметки

- Пример на ABI v4 (`docs/specs/plugins-v4.md`): кроме конвейеров `metadataSearch` и
  `importSubmit` показаны все четыре точки расширения (`feed`, `trackMenu`, `profileMenu`,
  `serverMenu`), события `onEvent` и `action`; `httpGet`/`httpRequest` — в `Mb::Addon`.
- `runtime: "shared"` — аддон загружается в процесс ядра (`dlopen`); для тяжёлых/опасных
  зависимостей предусмотрен `runtime: "process"` (TDLib уже живёт отдельным процессом).
- Сборка в реальном проекте — тем же Nix-тулчейном, что и ядро (ABI-совместимость).
