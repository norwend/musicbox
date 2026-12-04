# MusicBox

Персональный музыкальный стриминг: ваш сервер отдаёт музыку на iPhone, друзья со своими серверами
объединяются через федерацию (ActivityPub, Funkwhale-совместимо). Сервер — C++23 с модулями,
бизнес-логика клиента — общее C++-ядро, UI — нативный SwiftUI (iOS 26+).

**Статус: фаза 0 — проектирование завершено, реализация по роадмапу.**

## Компоненты

| Компонент | Стек | Где описано |
|---|---|---|
| `server/` — музыкальный сервер | C++23 (модули), Boost.Beast, SQLite, ffmpeg, TagLib | [docs/architecture.md](docs/architecture.md) |
| `core/` — общее ядро клиента `mbcore` | C++23 (module-first), мост C API | [docs/client-core.md](docs/client-core.md) |
| `ios/` — приложение (UI только) | Swift 6, SwiftUI, iOS 26+ | [docs/ios.md](docs/ios.md) |
| Аддоны | C-ABI `.so`, dlopen, контент-контракты | [docs/addons.md](docs/addons.md) |
| Федерация | ActivityPub (подмножество Funkwhale) | [docs/federation.md](docs/federation.md) |

## Документация

- [architecture.md](docs/architecture.md) — карта системы, модули сервера, потоки данных, безопасность, эксплуатация
- [library.md](docs/library.md) — сканирование «хаотичной» библиотеки, форматы, cue, дедупликация
- [metadata.md](docs/metadata.md) — обогащение метаданных из интернета (MusicBrainz, AcoustID, LRCLIB)
- [addons.md](docs/addons.md) — аддон-движок: ABI, манифест, контент-контракты, discovery, паки
- [ingestion.md](docs/ingestion.md) — источники загрузки: Bandcamp, Telegram (TDLib), вручную
- [client-core.md](docs/client-core.md) — C++-ядро клиента, SPI плеера, мост Swift
- [ios.md](docs/ios.md) — SwiftUI-только-UI, аудио-движки, CI без Mac
- [ui-and-shaders.md](docs/ui-and-shaders.md) — Liquid Glass/HIG, каталог шейдеров
- [federation.md](docs/federation.md) — ActivityPub, Funkwhale-совместимость, квоты, GC, хабы
- [dsl.md](docs/dsl.md) — DSL для UI (фаза 6)
- [api/openapi.yaml](docs/api/openapi.yaml) — контракт REST API
- [roadmap.md](docs/roadmap.md) — фазы 0–7 с критериями приёмки
- [decisions/](docs/decisions/) — записи архитектурных решений (ADR 0000–0010)

## Быстрый старт (spike сервера)

```sh
# Linux с GCC ≥15 (или Clang ≥19 + libc++), CMake ≥3.28, Ninja:
cmake -S server -B build/server -G Ninja
cmake --build build/server
build/server/mb-core-test
```

Либо через Nix (пиннит тот же тулчейн, что и CI):

```sh
nix develop ./infra#server -c cmake -S server -B build/server -G Ninja
nix develop ./infra#server -c cmake --build build/server
```

## Принципы

1. Файлы пользователя неприкосновенны: индексация на месте, никаких перемещений.
2. Swift — только UI; вся логика клиента в `mbcore` (C++23), Android позже — через DSL на то же ядро.
3. Аддоны живут на сервере; приложение рендерит стандартизированные контент-контракты.
4. Музыка остаётся музыкой: в федерации нет чатов и комментариев — только подписки, «сейчас
   играет», лайки, шаринг плейлистов. Уведомления наружу — отдельный класс аддонов `bridge`.
5. Легально: с Bandcamp качаем только бесплатный контент, аудио в федерации закрыто по умолчанию.
