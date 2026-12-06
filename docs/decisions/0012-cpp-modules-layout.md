# ADR-0012: C++-модули сервера — `.cppm`-интерфейс, implementation partitions и implementation units

- **Статус:** принято (решение владельца от 2026-12-06 по итогам спайка MOD-1-1)
- **Дата:** 2026-12-06

## Контекст

Сервер переводится на C++23-модули ([ADR-0001](0001-cpp23-modules.md)); спецификация
`docs/specs/modules.md` (MOD-1) требует implementation partitions и «всё в модульных
юнитах, без `.hpp`/`.cpp` "вне модулей", где это возможно». Владелец поставил вопрос:
**почему `.cppm` + `.cpp`, а не всё в `.cppm`?**

Фактическая раскладка на момент решения (`server/CMakeLists.txt`): 13 интерфейсных
модулей `server/src/*.cppm` + interface partition `mb.http.shared.cppm` (+ SDK-модуль
`plugins/sdk/mb.plugin.cppm`) в `FILE_SET CXX_MODULES` и 12 implementation units —
обычные PRIVATE-исходники `server/src/*_impl.cpp` с `module mb.x;`.

Ответ по пунктам:

1. **BMI каждого импортёра.** Интерфейсный юнит компилируется в BMI (CMI), который
   читают импортёры. Реализация, лежащая в интерфейсном `.cppm`, входит в
   интерфейсную зависимость: правка тела меняет интерфейсный юнит/BMI и инвалидирует
   импортёров — пересобираются все, кто делает `import mb.x;`, а не только один
   объект с последующей линковкой. Тонкий интерфейс и реализация в отдельном
   модульном юните дают минимальный радиус инкрементальной пересборки (замеры —
   в разделе «Результаты замеров спайка MOD-1-1»).
2. **Повторные определения и ограничения GCC 16/boost.** Boost — header-only;
   `boost::asio` эмитится не как `STB_GNU_UNIQUE`, поэтому попадание boost-сущностей
   в интерфейс/несколько TU даёт повторное определение (например,
   `keyword_tss_ptr<...>::value_`) при линковке. GCC 16 вдобавок отклоняет экспорт
   объявлений, ссылающихся на boost-типы из global module fragment (GMF)
   («exposes TU-local entity»). «Всё в `.cppm`» означало бы держать boost-зависимые
   объявления в экспортируемом интерфейсе — этот путь закрыт.
3. **Не выходить из модульной модели.** Implementation units — такие же модульные
   юниты (`module mb.x;`), а не `.cpp` «вне модулей»: GMF (`module;`) используется
   только для C/boost-заголовков, которые нельзя импортировать (C-заголовки) или
   которые не поставляются модулями (boost). Бизнес-код остаётся в модульных юнитах.
4. **Partitions — разделение без выхода из модульной модели.** Партиция — модульный
   юнит `module mb.x:part;`, он позволяет разделить интерфейс/реализацию на несколько
   юнитов одного модуля, не возвращаясь к `.hpp`-включениям. Пример в дереве:
   `mb.http:shared` — interface partition с boost-независимым контрактом;
   boost-зависимые помощники вынесены в `mb.http_shared.hpp` (см. раздел
   «История `mb.http_shared.hpp`»).

Итог: `.cppm` — тонкий интерфейс, `.cpp`-юниты — реализация; всё остаётся
модульными юнитами. «Всё в `.cppm`» проигрывает по инкрементальной сборке и
упирается в ограничения boost/GCC 16.

## Решение

По итогам спайка MOD-1-1 (GCC 16.2, CMake 4.5) владельцем принято:

1. **Интерфейс — `.cppm`.** Только экспортируемые объявления; boost-зависимые
   объявления и типы не экспортируются.
2. **Implementation partitions** (`module mb.x:part;`, в т. ч. `module mb.x:impl;`)
   регистрируются в `FILE_SET CXX_MODULES`. Primary-интерфейс **не импортирует**
   партиции и не
   меняется; внутри партиции при необходимости импортируются primary и/или
   interface-партиции (`import mb.x;`, `import :shared;`). Определения из партиций
   линкуются в тот же таргет. Схема проверена минимальным экспериментом
   GCC 16.2/CMake 4.5: partitions в `FILE_SET CXX_MODULES`, primary без импорта —
   сборка и линковка зелёные. Для boost-зависимого кода действует ограничение
   п. 7.
3. **Implementation units** (`module mb.x;`, `.cpp`) — обычные PRIVATE-исходники;
   используются, когда отдельная партиция не нужна. База после MOD-1-1: `mb.cue` —
   implementation unit (вариант Б спеки после спайка). После MOD-1-3
   implementation units: `mb.http`, `mb.http_shared_impl.cpp`, `mb.net`, `mb.cue`;
   non-boost модули переведены в partitions (см. п. 6, 7).
4. **Схема MOD-1-1 не используется:** primary с `import :impl;` и implementation
   partition `module mb.x:impl;`, импортирующая primary, нереализуема —
   циклическая зависимость CMI (CMake: «Circular dependency detected in the C++
   module import graph. See modules named: "mb.cue", "mb.cue:impl", "mb.library"»;
   GCC: «imports must be built before being imported» для обоих порядков
   компиляции), а `import :impl;` в конце интерфейса запрещён («post-module-declaration
   imports must be contiguous»).
5. **Ограничение CMake:** у партиции не может быть одновременно interface-юнита и
   второго юнита с тем же именем («multiple rules generate … M-s.gcm»), поэтому
   `mb.http:shared` остаётся interface partition (`mb.http.shared.cppm`), а
   `mb.http_shared_impl.cpp` остаётся implementation unit `module mb.http;`.
   Партиции `:core`, `:media`, `:federation` в `mb.http` не вводятся: их
   отклоняет GCC 16.2 (см. п. 7), файлы остаются implementation units.
6. **MOD-1-3** выполняется по этой схеме: `.cppm`-интерфейсы не меняются,
   партиции — в `FILE_SET CXX_MODULES`, `mb.http_shared.hpp` не трогается.
   По итогам MOD-1-3 схема применена **частично** (см. п. 7): partitions получили
   только non-boost impl-файлы — `mb.plugins:impl`, `mb.federation:impl`,
   `mb.delivery:impl`, `mb.watch:impl`, `mb.proc:impl`.
7. **Ограничение GCC 16.2: boost внутри implementation partition.**
   Implementation partition, в purview которой инстанцируются boost-шаблоны,
   GCC 16.2 отвергает:
   `boost/intrusive/list.hpp:1351:19: error: «…iterator_to(…)» exposes TU-local
   entity «…boost::intrusive::detail::uncast(…)»` (note: «declared with internal
   linkage»; до 12 диагностик на файл, также `bstree_algorithms.hpp:922/785/226`).
   Причина: `boost::intrusive`-шаблоны инстанцируются в purview партиции, а
   `uncast` — TU-local сущность из GMF; GCC 16.2 трактует это как exposure для
   любого partition. Тот же код в implementation unit компилируется.
   Минимальное репро (MOD-1-3): `module;` + `#include <boost/beast/http.hpp>` +
   `module M:part;` с использованием `basic_fields` → ошибка; тот же файл с
   `module M;` → OK. `nlohmann::json` в партиции проходит; `-fpermissive`,
   `-Wno-expose-global-module-tu-local`, `-Wno-template-names-tu-local`,
   `-Wno-external-tu-local`, `import M;` в партиции и `export module` не помогают.
   Затронуты: `mb.http:core`, `mb.http:media`, `mb.http:federation`, `mb.net` —
   остаются implementation units. Это тот же класс проблемы, что и шпилька
   `mb.http_shared.hpp` (см. раздел «История mb.http_shared.hpp»).
   **Частичное решение владельца (2026-12-06):** на GCC 16.2 partitions — только
   для non-boost файлов; boost-зависимые модули остаются implementation units;
   снятие ограничения — отдельной задачей при обновлении тулчейна.

## Результаты замеров спайка MOD-1-1

Окружение: GCC 16.2, CMake 4.5, Ninja, 16 CPU; `CMAKE_BUILD_PARALLEL_LEVEL=8`;
полная сборка — с чистого `build/server`; инкремент — после
`touch server/src/mb.cue_impl.cpp`. Цифры — из отчёта MOD-1-1 (t1).

| Замер | configure, s | Полная сборка, s | Шагов полной | Инкремент, s | Шагов инкремента | Что пересобирается на инкременте |
|---|---:|---:|---:|---:|---:|---|
| ДО (origin/main) | 0.457 | 28.958 | 95 | 1.707 | 12 | scan+dyndep, `mb.cue_impl.cpp.o`, 9 линковок |
| ПОСЛЕ (итоговое дерево, вариант Б) | 0.462 | 25.060 | 95 | 1.466 | 12 | scan+dyndep, `mb.cue_impl.cpp.o`, 9 линковок |

- Инкремент в обоих случаях пересобирает `mb.cue_impl.cpp.o` и линкует 9 целей:
  musicbox-server, mb-cue-tests, mb-signature-tests, mb-tags-tests, mb-cover-tests,
  mb-dbreset-tests, mb-search-tests, mb-sign-helper, mb-ws-probe.
- Повторные прогоны: полная сборка 28.494 s и 27.646 s, инкремент 1.786 s и
  1.592 s — разница в пределах разброса. Код варианта Б идентичен исходному
  (в `mb.cue_impl.cpp` добавлен только комментарий-вердикт), выигрыша по времени нет.
- Вариант А (primary с `import :impl;`) до компиляции не доходит: CMake падает на
  dyndep с циклической зависимостью CMI, поэтому полную сборку варианта А измерить
  нельзя.
- **Вывод:** вариант Б не даёт выигрыша по времени (в пределах шума) и не
  регрессирует сборку; главный результат спайка — доказанная невозможность схемы А
  на GCC 16.2/CMake 4.5 и выбор фактической схемы раздела «Решение».

## История mb.http_shared.hpp

`server/src/mb.http_shared.hpp` — **шпилька** (workaround), а не целевая архитектура.
Появился 2026-12-05 при расщеплении `mb.http` (1805 строк) на interface partition
`mb.http:shared` и группы маршрутов (коммит 7272934).

Причина: GCC 16 отклоняет экспорт объявлений, ссылающихся на boost-типы из GMF
(«exposes TU-local entity»), и эмитит `boost::asio` не как `STB_GNU_UNIQUE` — при
линковке это даёт повторное определение `keyword_tss_ptr<...>::value_`. Поэтому:

- в `mb.http.shared.cppm` — только boost-независимый контракт: `Route` и объявления
  `routeCore`/`routeMedia`/`routeFederationPublic`/`routeFederationApi`; `Ctx`
  объявлен вперёд;
- boost-зависимые объявления (`Ctx` и помощники `sendJson`/`sendError`/…,
  `authorized`, `parseBody` и т. п.) и их использование — в `mb.http_shared.hpp`.
  Заголовок включается в implementation units ПОСЛЕ `module mb.http;`, импортов и
  `import :shared;`; сам boost-заголовков не включает — они должны быть уже включены
  в GMF каждого `*_impl.cpp`, чтобы boost-сущности прикреплялись к глобальному
  модулю одинаково во всех TU. Подробности — в комментарии файла.

Условие удаления: сборка с этим файлом зелёная одновременно на GCC 16 и
Clang/Xcode 26. Удаление — **отдельной задачей** (MOD-1-4), не в MOD-1-3;
«выпиливать силой» до выполнения условия запрещено (non-goals спеки). В MOD-1-3
файл не трогается.

MOD-1-3 подтвердил тот же класс проблемы: boost-инстанцирования в purview
implementation partition GCC 16.2 не принимает («exposes TU-local entity»,
см. п. 7 «Решения»); поэтому шпилька `mb.http_shared.hpp` остаётся, а
boost-зависимые `mb.http`-юниты — implementation units.

## Отказ iOS-спайка MOD-4-1: mbcore остаётся на заголовках

§MOD-4-1 (`docs/specs/modules.md`) — gate-спайк: перевести **только** `mbcore.models`
и `mbcore.http` на C++-модули (интерфейсные юниты + implementation partition
`mbcore.http:posix`) и проверить сборку под iOS (Xcode 26, device + simulator,
Debug/Release, Xcode-генератор) **до** полной конвертации mbcore. Linux-часть спайка
собрана и зелёная (`mbcore` 4/4, сервер 6/6, e2e «PLUGINS E2E OK»), но iOS-гейт
**красный по вине тулчейна**, а не кода спайка.

**Evidence (GitHub Actions, репозиторий `norwend/musicbox`):**

- Gate на спайке: RUN [47648897673](https://github.com/norwend/musicbox/actions/runs/47648897673),
  job `ios` [146080153899](https://github.com/norwend/musicbox/actions/runs/47648897673/job/146080153899) — **failed**.
- Apple Clang spike (изолированные минимальные модульные юниты): RUN
  [47651462731](https://github.com/norwend/musicbox/actions/runs/47651462731) — шаги
  «Native modules» и «Compiler-only probes» **failed** (все 15 вариантов).
- Версии: Xcode 26.6 (17F113), Apple clang 21.0.0, CMake 4.5.1.

**Точные причины:**

1. **В Xcode-тулчейне нет `clang-scan-deps`.** CMake 4.5.1 не может построить
   импорт-граф и отказывается: «compiler does not provide a way to discover the
   import graph dependencies». Без сканера C++-модули для AppleClang в CMake
   не поддерживаются в принципе.
2. **Apple Clang 21.0.0 не парсит named modules**: `expected template`,
   `unknown type name 'module'` — все 15 вариантов минимальных юнитов
   (интерфейс `export module M;`, implementation unit `module M;`, partitions,
   импорты) дают parse-ошибки; `import std;` тоже не парсится. Это отсутствие
   поддержки синтаксиса C++20/23-модулей в Apple-компиляторе, а не частичная
   реализация.
3. **Путь «CMake + Ninja для iOS» не годится как обход Xcode-генератора**: сканера
   в тулчейне нет, а CMake поддерживает сканирование модулей только генераторами
   Ninja / Ninja Multi-Config / Visual Studio (Xcode-генератор не поддерживает
   C++-модули вовсе). iOS-сборка `mbcore` в CI — `cmake -G Xcode` со step
   «Build mbcore for iOS (device + simulator)».

**Откат по праву §MOD-4-1** («красный (Xcode-generator не тянет
CXX_MODULES/header units) → откат на заголовки для mbcore целиком»):

- `mbcore` откачен на заголовки; ветка `feat/mod-4-1` сброшена на `main` —
  диффа по `core/` нет (итог ветки — только docs-only коммит с этой записью).
- **MOD-4-2 отменена**: полная конвертация mbcore на модули не выполняется.
  `mbcore` остаётся на `.hpp`-заголовках; iOS/Swift-клиент продолжает работать
  через стабильный C-API `core/include/mbcore/capi.h` (ABI v3, не менялся).
- Серверная модулизация (MOD-1…MOD-3, SDK/примеры) от этого отказа не зависит
  и выполнена по своим правилам (см. разделы выше).

**Условие возврата к MOD-4** (пересмотр — отдельной задачей/решением владельца):

1. Apple Clang получает поддержку C++20/23 named modules (`export module`,
   `import`), а CMake — AppleClang-сканирование модулей (`clang-scan-deps` в
   Xcode-тулчейне и поддержка модулей Xcode-генератором); **или**
2. отдельное решение о сборке `mbcore` для iOS через Homebrew LLVM (Clang с
   модулями) с линковкой в Xcode-приложение, которое остаётся на AppleClang;
   требует проверки совместимости ABI/рантайма libc++ и отдельного CI-джоба.

До выполнения любого из условий `mbcore` на модули не переводится.

## Последствия

Правило для всех будущих модулей сервера (по итогам спайка MOD-1-1 и решения
владельца):

1. **Интерфейс — тонкий `.cppm`**: только экспортируемые объявления; никаких
   boost-зависимых сущностей в экспортируемом интерфейсе.
2. **Implementation partitions** (`module mb.x:part;`) — в `FILE_SET CXX_MODULES`;
   primary их НЕ импортирует; партиция сама импортирует primary/interface-партиции.
   Одна партиция — не более одного interface-юнита; совмещать interface partition и
   implementation unit с одним именем нельзя (CMake «multiple rules generate …»).
3. **Implementation units** (`module mb.x;`, `.cpp`) — обычные PRIVATE-исходники:
   для реализации, которой не нужна отдельная партиция; их тела не попадают в BMI.
4. **Boost/C-заголовки — только в GMF** (`module;`) implementation units; экспорт
   объявлений, ссылающихся на них, запрещён (GCC 16, `STB_GNU_UNIQUE`).
5. **Шпильки не удалять без условия**: `mb.http_shared.hpp` — до зелёной сборки на
   GCC 16 и Clang/Xcode 26, отдельной задачей.
6. **Проверка каждого изменения раскладки** — полная сборка + ctest по MOD-7;
   замеры инкремента — при изменении схемы (interface/unit/partition).
7. Решение **пересматривается при обновлении тулчейна**: если CMake/GCC позволят
   primary импортировать implementation partition без цикла, схему можно упростить;
   до этого действует текущее правило.
8. **Boost в implementation partition запрещён на GCC 16.2** (TU-local exposure из
   `boost::intrusive`, см. п. 7 «Решения»): такие файлы остаются implementation
   units; partitions — только для кода, который не инстанцирует boost-шаблоны в
   purview. Ограничение снимается при обновлении тулчейна отдельной задачей.
9. **`mbcore` остаётся на заголовках** (см. раздел «Отказ iOS-спайка MOD-4-1»):
   Apple Clang 21.0.0 / Xcode 26.6 не поддерживают named modules, в Xcode-тулчейне
   нет `clang-scan-deps`; MOD-4-2 отменена. Возврат к конвертации — только при
   выполнении условия возврата из того же раздела.
