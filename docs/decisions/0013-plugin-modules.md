# ADR-0013: Плагины как C++-модули (компиляция) и dlopen по C-ABI (рантайм)

- **Статус:** принято
- **Дата:** 2026-12-06

## Вопрос владельца

«Можно ли сделать сами плагины модулями, стоит ли свеч?»

## Ответ

**Да, на этапе компиляции.** Каждый аддон уже C++-модуль:

- пример аддона — модульный юнит `mb.<name>` (`export module mb.<name>;`): интерфейс
  с классом аддона; при необходимости — implementation partition (эталон:
  `mb.xmpp.cppm` + `mb.xmpp:impl`). В типовом случае аддон — один `.cppm`
  (GMF + `export module` + `import mb.kit;` + класс + `MB_PLUGIN(Class);`).
  Как и в серверных модулях, primary не импортирует implementation partition
  (цикл CMI, MOD-1-1): её компилирует CMake по `FILE_SET CXX_MODULES`, а партиция
  импортирует primary за объявлением класса — проверено сборкой и работой `.so`
  в e2e;
- SDK — модули: `mb.plugin` (C-ABI-контракт, `MbPluginV1`/`MbPluginEntryFn`,
  `mb_plugin_abi = 3`), `mb.kit` (эргономичный C++-API, мост `Mb::Bridge`,
  `Mb::Ctx`) и `mb.json` (nlohmann за GMF, `export using nlohmann::json`);
- автор пишет класс и одну строку `MB_PLUGIN(MyAddon);` — без `extern "C"`, без
  типов ABI, без `#include` в бизнес-коде.

**Рантайм-загрузка остаётся dlopen по C-ABI.** В стандарте C++ нет загрузки
модулей в рантайме: модуль — единица компиляции, а не формат загрузки. Поэтому
ядро по-прежнему грузит `.so` через `dlopen` и ищет символ `mbPluginEntry`
(`dlsym`). Граница `MbPluginV1` — намеренная и невидимая для автора: C-ABI-типы и
мост скрыты в SDK (MOD-3), ABI v3 не меняется.

Итоговый dlopen/dlsym-аудит (MOD-3-2): фактические вызовы остались только в
`server/src/mb.plugins_impl.cpp:85,90` и
`server/plugins/sdk/host/mb_harness.cpp:36,38`. Из примеров плагинов они удалены:
`examples/mock/host/mb_host_demo.cpp` удалён как дубль SDK-харнесса, XMPP-самотест
работает через общий `mb_harness` без dlopen (ctest-таргет `xmpp_transport`
1/1 Passed). Вхождения в комментариях — `server/src/mb.plugins.cppm:4` и
`server/plugins/sdk/mb.plugin.cppm:9` (текст, не вызовы).

## Результаты MOD-3-1

Header units — основной вариант по §MOD-3-1 (MUST попробовать первым):
`mb_kit_entry.h` (макрос `MB_PLUGIN`) в `FILE_SET CXX_MODULES`, пример делает
`import <mb_kit_entry.h>;`. На GCC 16.2 / CMake 4.5 **не собирается** — падает
generate. Точная команда воспроизведения:
`cmake -S server/plugins/examples/mock -B .../build -G Ninja`:

```
CMake Error in CMakeLists.txt:
  Target "mb_plugin_module" has source file .../mb_kit_entry.h in a
  "FILE_SET TYPE CXX_MODULES" but it is not scheduled for compilation.
-- Generating done.
-- CMake Generate step failed.
```

Причина — ограничение CMake: мануал cmake-cxxmodules прямо говорит
«For all generators: Header units are not supported».

Поэтому — **fallback строго по спеке**: `#include <mb_kit_entry.h>` ровно в GMF
(`module;`) модуля примера — 11/11 примеров; в бизнес-коде `#include` нет.
Header unit остаётся задокументированным основным вариантом: когда CMake начнёт
поддерживать header units, fallback заменяется на `import <mb_kit_entry.h>;`
без изменения авторского кода.

Аудит MOD-3-2 (подробно — в разделе «Ответ»): вызовы `dlopen`/`dlsym` — только в
`server/src/mb.plugins_impl.cpp` и `server/plugins/sdk/host/mb_harness.cpp`;
в `server/plugins/examples/` — ноль.

## Свечи стоят

**Да.** Что получено:

- **Единый стиль.** Все 11 примеров — модули `mb.<name>` с `MB_PLUGIN(Class)`;
  сборка единая — CMake + Ninja (Makefiles удалены); каркас `mb-addon.sh new`
  генерирует модульный аддон (`mb.<name>.cppm` + `MB_PLUGIN` + `CMakeLists.txt` +
  `tests.txt`); e2e и самотесты — через SDK-харнесс.
- **Гигиена.** Нулевой C-код у авторов: `grep 'extern "C"' examples/*/src/` —
  пусто; `grep 'void\*\|MbCtxV1\|MbPluginV1' examples/*/src/*.cpp*` — пусто;
  `dlopen`/`dlsym` в примерах — ноль. Автор пишет класс и одну строку
  `MB_PLUGIN(MyAddon);`.
- **ABI не меняется.** `mb_plugin_abi = 3`, `MbPluginV1`/`MbCtxV1` не менялись
  (MOD-3 не трогал `server/src`, `core`, `docs`, `ios`); загрузчик ядра совместим.
- **Проверки.** server build+ctest 6/6; core 4/4; e2e «PLUGINS E2E OK» (все аддоны
  загружены); 11/11 примеров собираются циклом MOD-7, у всех `.so` символ
  `mbPluginEntry` (`nm -D` → `T mbPluginEntry`); xmpp self-test 1/1; mock harness
  3/3.

Цена и ограничения: рантайм-загрузка всё равно C-ABI/dlopen (в стандарте нет
рантайм-модулей); header unit для `MB_PLUGIN` пока недоступен на CMake 4.5 —
fallback `#include` в GMF зафиксирован здесь и снимается при поддержке header
units в CMake. В этой фазе ABI v3 заморожен; расширение C-ABI — фаза PLUG (v4),
не здесь.
