# ADR-0005: Аддон-движок: ABI, манифест, контент-контракты

- **Статус:** принято
- **Дата:** 2026-12-04

## Контекст

Требование: источники загрузки и метаданных — активируемые модули; включил на сервере —
функционал появился в телефоне без обновления приложения; расширяемость закладывается и для
других фич (bridge, хабы). См. [addons.md](../addons.md).

## Решение

1. **Граница**: аддоны живут только на сервере (`plugins/*.so`, dlopen); клиент получает
   **паки** (после авторизации) и **контент-контракты** (ReleaseCard, TrackListItem,
   SearchResults, FeedSection, RecommendationCard, HubPage), которые рендерит сам, нативно по HIG.
2. **ABI v1** — обычный именованный модуль SDK `mb.plugin` (без C-заголовка и макросов,
   Linux-only): POD-структуры `MbCtxV1`/`MbPluginV1`, колбэки операций, версия —
   `mb_plugin_abi` (constexpr); C-линковка — только у точки входа `mbPluginEntry`
   (иначе `dlsym` не найдёт символ); STL/исключения через границу не ходят.
3. **Манифест**: capabilities (`import.source`, `metadata.*`, `scrobble`, `recommend`,
   `bridge.telegram`, `bridge.xmpp`, будущий `hub.provider`), `configSchema` (JSON Schema),
   permissions, `runtime` (`shared`|`process`), `defaultEnabled`.
4. **Isolation**: ядро живо при падении аддона (try-зоны, watchdog, авто-деактивация после N
   крашей); `runtime: process` — v2; TDLib уже отдельным процессом `mb-telegramd`.
5. **Discovery**: `GET /providers?capability=` + WS `providers.changed`; экран «Добавить
   музыку» строится из `formSchema`; результаты — контракты; импорт — общий конвейер `mb.ingest`.
6. Dogfooding: первые аддоны (MB/AcoustID/CAA/LRCLIB, Bandcamp, Telegram, last.fm) пишутся
   поверх SDK.
7. Язык реализации аддона свободный: внутри — C++23 с модулями (`import mb.plugin;`,
   `import std;` — модуль std из `bits/std.cc` либstdc++, CMake ≥ 4 при GCC 16 делает это
   автоматически); C-линковка — только у точки входа (нет стабильного C++ ABI через dlopen).
8. **DX**: поверх ABI — эргономичный модуль `mb.kit` (базовый класс `Mb::Addon`, мост
   `Mb::Bridge` с перехватом исключений и владением памятью, реэкспорт `std`), скаффолдер
   `mb-addon new/build/test` и локальный тест-харнесс с декларативными тестами. Автор пишет
   один класс + точку входа; детали ABI, сборки модулей и std.o скрыты.

## Последствия

- Сборка аддонов — тем же Nix-тулчейном (ABI-совместимость гарантирована флейком).
- Контракты аддитивны (новые поля опциональны); манифест версионируется.
- Отклонено: компилируемые модули (нет «активации»), server-driven UI (HIG-качество страдает).
