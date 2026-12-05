# MusicBox: архитектура системы

> Фаза 0. Источник истины по структуре системы. Детали подсистем — в соседних документах:
> [library.md](library.md), [metadata.md](metadata.md), [addons.md](addons.md), [ingestion.md](ingestion.md),
> [client-core.md](client-core.md), [ios.md](ios.md), [federation.md](federation.md), [api/openapi.yaml](api/openapi.yaml).

## 1. Обзор

MusicBox — персональный музыкальный стриминг: один сервер на человека, музыка лежит у владельца,
телефон играет её откуда угодно. Друзья заводят свои серверы и соединяют их федерацией
(ActivityPub, совместимо с Funkwhale — см. [federation.md](federation.md)). В финальной фазе — урезанный
интероп с публичными библиотеками инстансов Funkwhale («чтобы музыки было больше»).

Три исполняемых компонента:

| Компонент | Стек | Роль |
|---|---|---|
| `server/` — `musicbox-server` | C++23, именованные модули, Boost.Beast/Asio, SQLite, ffmpeg, TagLib | библиотека, REST+стриминг, аддоны, федерация |
| `server/plugins/` — аддоны | C ABI (`.so`, dlopen), либо отдельный процесс | источники загрузки, метаданные, last.fm, bridge |
| `server/mb-telegramd` | C++ + TDLib, отдельный процесс | Telegram-импорт (файлы > 20 МБ) |
| `core/` — `mbcore` | C++23, API — заголовки, модули внутри (где поддерживаются) | вся бизнес-логика клиентов (iOS, позже Android) |
| `ios/` — приложение | Swift 6 + SwiftUI, iOS 26+ | **только UI**: вёрстка, биндинги, шейдеры |

Принцип «Swift — только UI»: ни строка бизнес-логики не пишется на Swift; `mbcore` целиком
тестируется на Linux и переиспользуется Android-клиентом (через DSL-рендерер, фаза 6).

## 2. Карта системы

```
[Аддоны сервера]        [Сервер musicbox-server (C++23, модули)]           [iOS: SwiftUI (только UI) + mbcore (C++23)]
Bandcamp ─┐             mb.plugins (реестр, dlopen, C-ABI)                 ┌ UI: Библиотека, Плеер, «Добавить музыку»
Telegram(импорт) ─┼──►  mb.library: скан→TagLib/ffprobe→cue→дедуп          │    (контент-контракты), Друзья, «Для тебя»
upload/watch ─┘         mb.http/API: REST + stream(Range) + WS             ├ mbcore: модели, сеть, очередь, синк, офлайн,
MB/AcoustID/CAA/LRCLIB  аддоны metadata.* (ядро — только конвейер)                          │    избранное/плейлисты, fed-клиент, скробблинг
last.fm · bridge-аддоны mb.authz (RBAC, квоты, GC)                         └ мост C API/ObjC++; аудио-движки нативные
(Telegram-уведомл.,     mb.media: ffmpeg (cue, ALAC/AAC, обложки)          (AVPlayer → CustomEngine) за SPI из mbcore
 XMPP XEP-0118)         mb.federation: ActivityPub (inbox/outbox) ────────────► серверы друзей / федиверс / Funkwhale
```

## 3. Модули сервера (именованные модули C++23)

| Модуль | Ответственность | Ключевые зависимости |
|---|---|---|
| `mb.core` | конфиг (CLI-флаги), логгер (`std::println`), утилиты | std |
| `mb.plugins` | реестр аддонов: dlopen, манифесты, конфиги, lifecycle, изоляция | см. [addons.md](addons.md) |
| `mb.library` | сканирование, теги, cue-разделение, дедуп, индекс, плейлисты | TagLib, ffprobe, [library.md](library.md) |
| `mb.http` | HTTP-сервер/клиент (Beast+Asio), роутер, middleware (auth/логи/rate-limit), WebSocket | Boost, OpenSSL |
| `mb.federation` | WebFinger/Actor/NodeInfo, HTTP Signatures, inbox/outbox (подписи/верификация) | [federation.md](federation.md) |
| аддоны `metadata.*` | поиск метаданных, обложки и тексты — через провайдеров (ядро — только конвейер) | [addons.md](addons.md) |
| `mb.plugins` + staging | конвейер импорта: аддон пишет в staging → `mb.library` сканирует | [ingestion.md](ingestion.md) |
| `mb.authz` | principals, роли, действия, квоты, политики хранения, GC | [federation.md §8](federation.md) |
| `mb.delivery` | персистентная очередь доставки ActivityPub (sign + HTTP POST через `mb.net`) | [federation.md](federation.md) |
| `mb.events` | шина событий: library.updated, track.enriched, providers.changed, now_playing, friend_activity, import_complete, hub_updated | — |

**Граница `mb.federation`:** модуль проектируется как библиотека — публичный API (`mb.federation.*`), ноль
зависимостей от внутренностей ядра (только события из `mb.events` и контракты). В фазе 7
выделяется в отдельный проект без переписывания ([ADR-0006](decisions/0006-federation.md)).

**`mb.media` (фактическое состояние):** отдельного модуля нет — оркестрация ffmpeg живёт в
`mb.http` (транскод ALAC/AAC с кэшем `data/cache/transcode`, превью с кэшем `data/preview`) и
`mb.library` (cue-разделение в `data/split`). Запуск — fork/execv (модуль `mb.proc`), без shell;
кэши производных — tmp+rename + LRU/квота.

**Модульная политика:** сторонние библиотеки потребляются классическими заголовками, обёрнутыми
в приватные partition-модули. `import std;` включается `try_compile`-пробой с автоматическим
fallback на `<...>` ([ADR-0001](decisions/0001-cpp23-modules.md)).

## 4. Потоки данных

### 4.1 Импорт (все источники)
```
источник (аддон/upload/watch) → data/staging/ → валидация формата → [cue-разделение] →
TagLib-теги → хэш/дедуп → запись в SQLite → задача обогащения в jobs → WS: library.updated
```

### 4.2 Воспроизведение
```
mbcore: очередь → GET /tracks/{id}/stream?fmt= → AVPlayer (Range-запросы) →
   либо original (MP3/AAC/ALAC), либо транскод: ffmpeg → data/cache/ (LRU) → 206-ответы
события: POST /tracks/{id}/scrobble → mb.events → (last.fm-аддон, bridge-аддоны, mb.federation Listen)
```

### 4.3 Федерация (подробно — [federation.md](federation.md))
```
локальное событие (Listen/Like/Create) → mb.federation: активность в outbox → подпись HTTP Signatures →
POST в inbox'ы подписчиков → их обработка → их WS → экран «Друзья»
входящее → проверка подписи → payload в БД → роутер активностей → эффект (запись/событие)
```

## 5. Хранение

| Путь | Содержимое | Политика |
|---|---|---|
| музыка (любое место диска) | оригиналы: FLAC/MP3/WAV/AIFF/OGG/Opus/AAC/ALAC | **индексация на месте, файлы не перемещаются** |
| `data/art/` | обложки (`<release-mbid>.jpg` + локальные) | бессрочно |
| `data/split/` | результаты cue-разделения | hardlink/copy по политике ([library.md](library.md)) |
| `data/cache/transcode/` | транскод-кэш (ALAC/AAC), атомарный tmp+rename | LRU, квота 2 ГБ по умолчанию |
| `data/preview/` | 10-сек превью (m4a/mp3), атомарный tmp+rename | без квоты (см. `mb.media` выше) |
| `data/staging/` | загрузки до валидации | очищается после импорта |
| `data/musicbox.db` | SQLite (WAL) | бэкап файлом |

Таблицы (фактическая схема фазы 1): `artists`, `albums` (не `releases`), `tracks`,
`track_lyrics`, `playlists`, `playlist_items`, `plays`, `favorites`, `jobs`, `plugins`
(колонка `config_json`), `settings`, `quotas`, `activities`, `deliveries`, `followers`,
`blocked_domains`. Отложено (по плану): `users`, `tokens`, `principals`, `artist_credits`,
`track_artists`, отдельная `plugin_config`, `artwork`, FTS5.

## 6. HTTP и безопасность

- Сервер слушает `127.0.0.1:PORT` (или LAN) **за Caddy**; Caddy даёт TLS (Let's Encrypt) и
  проксирует `/api`, `/stream`, `/ws`, `/.well-known/*`.
- Аутентификация: Bearer-токен (`Authorization`), фаза 1 — один пользователь; модель `users`
  заложена сразу (под федерацию и будущую мультипользовательность).
- Ошибки — RFC 7807 (`application/problem+json`); пагинация — курсорная.
- Стрим-контракт: обязательная поддержка Range (206, `If-Range`), корректные
  `Content-Type`/`Content-Length`/`Accept-Ranges`.
- Федеративные запросы — HTTP Signatures (идентичность) + `mb.authz` (права/квоты);
  дефолты федерации — закрытые ([federation.md §8](federation.md)).
- Логи: структурированные, без токенов; ротация через systemd/journald.

## 7. Модель исполнения

- Asio: один `io_context` на поток (по числу ядер), корутины C++20 для HTTP-обработчиков.
- SQLite: WAL; запись через выделенный executor (или `BEGIN IMMEDIATE`-секции), чтения — WAL-режим.
- Фоновые задачи (enrich/импорт/доставка AP/GC): таблица `jobs` + воркеры; идемпотентность по
  ключу задачи; ретраи с экспоненциальным backoff; дроссели для внешних API.
- ffmpeg: сабпроцессы с лимитом конкурентности, таймаутами и гарантированным kill (зависшие
  процессы не должны копиться); запись в кэш атомарная (tmp + rename).
- Аддоны: dlopen в процессе, но с C-границей и защитой ядра ([addons.md](addons.md));
  TDLib — отдельный процесс `mb-telegramd` (изоляция крашей/потоков), IPC через локальный сокет.

## 8. Эксплуатация

- **systemd-юнит** `musicbox.service`: `Restart=on-failure`, лимиты памяти, `ProtectSystem=strict`
  (пишем только в `data/`), `PrivateTmp`.
- **Caddy**: `musicbox.example.com` → reverse_proxy на `127.0.0.1:8080`; для стримов — таймауты
  отключены/увеличены, буферизация выключена.
- **Бэкап**: `data/musicbox.db` (SQLite `.backup`) + каталог обложек; оригиналы музыки — вне
  бэкапа сервера (их владелец бэкапит сам); команда `musicbox-server backup` делает консистентный снимок.
- **Обновление**: schema-версия БД + миграции вперёд; конфиг TOML с дефолтами и валидацией.
- **Мониторинг**: `/api/v1/healthz` (живость), метрики-счётчики в лог/опц. Prometheus.

## 9. Соглашения об именовании

Единые правила для C++-кода (сервер, ядро клиента, аддоны):

| Сущность | Стиль | Примеры |
|---|---|---|
| Классы и структуры | PascalCase | `PluginHost`, `TrackRow`, `ApiClient`, `Queue` |
| Неймспейсы | PascalCase | `Mb`, `MBCore` |
| Функции и методы | camelCase | `parseArgs`, `streamUrl`, `metadataSearch` |
| Переменные и члены | snake_case | `track_id`, `plugins_dir`, `base_url_` |
| Константы и макросы | UPPER_SNAKE | `MBCORE_OK`, `MB_PLUGIN_EXPORT` |
| C-API (`extern "C"`) | camelCase с префиксом `mbcore` | `mbcoreClientCreate`, `mbcoreStreamUrl` |
| C-ABI-структуры аддонов | PascalCase | `MbCtxV1`, `MbPluginV1` |
| Модули C++ | `mb.*` — имя пакета (не неймспейс) | `mb.core`, `mb.plugin`, `mb.kit` |
| Swift | типы PascalCase, методы/переменные camelCase (конвенции языка) | `CoreClient`, `loadAlbums` |

Правило про Swift: классы — PascalCase, методы — camelCase (как и требует правило);
переменные в Swift остаются camelCase по конвенциям языка — snake_case применяется в C++.
Строки JSON (ключи API) не переименовываются — они часть контракта.

## 10. Решения и компромиссы

Записаны в [decisions/](decisions/): лицензия (0000), модули C++23 (0001), хранилище/доставка
(0002), скан библиотеки (0003), метаданные (0004), аддон ABI (0005), федерация (0006),
аудио-движок (0007), авторизация/квоты/GC (0008), iOS CI (0009), клиентское C++-ядро (0010),
графика/шейдеры (0011).
