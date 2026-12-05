# Gap-анализ: docs/ ↔ код

> Ревизия соответствия документации (`docs/*.md`, `docs/api/openapi.yaml`, `docs/decisions/*`)
> фактическому коду (`server/`, `core/`, `ios/`, `scripts/`, `server/plugins/`).
> Только находки; исходный код не изменялся. Дата сверки: 2026-12-05.

Сверялись все документы: roadmap.md, architecture.md, addons.md, library.md, metadata.md,
ingestion.md, federation.md, client-core.md, ios.md, ui-and-shaders.md, dsl.md, telegram-bot.md,
api/openapi.yaml, decisions/0000–0011. Код: `server/src/*`, `core/{include,src}/*`,
`ios/MusicBox/**`, `server/plugins/{sdk,examples}/**`, `.github/workflows/ci.yml`, `scripts/*`.

---

## 1. Сводка (TL;DR)

Проект находится в «рабочем, но не синхронизированном с доками» состоянии. Серверное ядро,
аддон-движок, mbcore/C-API и iOS-каркас в целом реализованы и согласованы друг с другом
(server/README.md — самый актуальный источник). Главные проблемы — в **документации**:

1. `docs/roadmap.md` содержит **взаимоисключающие статусы** одних и тех же фич
   (встроенный CUESHEET, WS-события, `bridge.xmpp`, Bandcamp, офлайн-менеджер, Now Playing,
   iOS-CI) — часть записей устарела, часть написана до финальной реализации.
2. `docs/api/openapi.yaml` заметно **отстал от реальных роутов**: часть маршрутов отсутствует
   в коде (`/auth/login`, `/library/artists/{id}`, `/library/years`, `/tracks/{id}`,
   `/library/organize`, `/packs/{id}/activate`), а большая часть реализованных маршрутов
   (`federation/*`, `profile`, `favorites`, `plays/recent`, `recommendations`, `preview`,
   `providers/{id}/search`, `jobs`, `library/enrich`) в нём не описана; кроме того, `servers.url`
   оканчивается на `/api/v1`, что ломает пути `/ws` и федеративных эндпоинтов.
3. Ряд «архитектурных» утверждений не соответствует коду: события `mb.events`, формат-детект
   «по содержимому», дедупликация по SHA-256, FTS5, `import_warnings`/`needs_enrich`,
   `provenance`-enum, изоляция падающих аддонов, `formSchema`, `runtime: process`.
4. Есть один **реальный клиент-серверный баг контракта**: `GET /api/v1/playlists` отдаёт
   голый JSON-массив, а `mbcore::ApiClient::playlists()` ожидает `{"items":[...]}`.

---

## 2. Таблица «желаемое по докам ↔ реализовано в коде»

Обозначения: ✅ реализовано, ⚠️ частично/с расхождением, ❌ не реализовано, «—» не применимо.

### 2.1. Стриминг-ядро (фаза 1, [roadmap.md §Фаза 1], [library.md], [architecture.md §4.2])

| Что заявлено в доках | Реализовано в коде | Статус |
|---|---|---|
| Скан «хаотичной» библиотеки TagLib (FLAC/MP3/WAV/OGG/…) | `mb.library` + TagLib `FileRef`; фильтр и формат — **по расширению** (`hasAudioExtension`/`formatOf`) | ⚠️ дока: «по содержимому, расширение игнорируется, ffprobe для WAV» |
| Cue: внешний `.cue` + встроенный FLAC CUESHEET | `mb.cue` (`parseCue`, `parseFlacCuesheet`, `readEmbeddedCuesheet`) + сплит ffmpeg в `data/split` | ✅ |
| Cue: chapters MP4/M4A | нет | ❌ (в library.md §3 помечено «фаза 1») |
| Cue: битый `.cue` → fallback «целым файлом» + `import_warnings` | при битом `.cue` только `++warnings` и пропуск файла | ⚠️ |
| SQLite-индекс, REST, Range-стриминг (206, ETag/If-Range) | `mb.db` (SQLite WAL), `mb.http` (streamTrack, 206/416, ETag/If-Range) | ✅ |
| Транскод ALAC/AAC (`fmt=alac|aac256|aac128`) | `streamTranscoded` (ffmpeg-пайп, chunked) | ✅ |
| `fmt=original` только для MP3/AAC/ALAC | `fmt=original` разрешён для **любого** формата (нет проверки) | ⚠️ |
| `playable_formats` отражает реальные форматы | всегда `["original","alac","aac256","aac128"]` (hardcode в `trackJson`) | ⚠️ |
| ETag/If-Range, sha256-проверка полного стрима в E2E | реализовано (ETag = размер+mtime) | ✅ |
| WS-события (фаза 1) | реализовано позже, как «фаза 2» (`GET /ws`, `mb.events`) | ⚠️ (противоречие в статусе, см. §4) |
| mbcore: сеть/репозиторий/очередь/офлайн | `mbcore` + `OfflineManager` + C-API | ✅ |
| iOS: SwiftUI + AVPlayer + Now Playing | `PlayerState` (AVPlayer + `MPNowPlayingInfoCenter` + `MPRemoteCommandCenter`) | ✅ (но next/prev отключены, scrobble не шлётся) |

### 2.2. Библиотека и метаданные (фаза 2, [library.md], [metadata.md])

| Что заявлено в доках | Реализовано в коде | Статус |
|---|---|---|
| Группировка `(album_artist|artist, album, release-MBID)` | `getOrCreateAlbum(artist_id, title)` — только artist_id + title | ⚠️ |
| Дедуп: SHA-256 + размер + длительность | дедуп только по `path` (`trackExists`) | ⚠️ |
| SQLite FTS5 + диакритика | `LIKE '%q%'` (без FTS5) | ⚠️ |
| Пропавший файл → статус `missing` | нет статуса `missing` | ❌ |
| `import_warnings` / `needs_enrich` в JSON трека | нет колонок/полей, `trackJson` их не отдаёт | ❌ |
| `POST /library/organize`, `DELETE /tracks/{id}` | нет маршрутов | ❌ |
| `GET /library/years` (фасеты) | нет маршрута | ❌ |
| Метаданные — только аддоны `metadata.*`, ядро — generic-конвейер | `library/enrich` + `metadata.lookup/artwork/lyrics` аддоны | ✅ |
| Авто-теги `POST /library/enrich` (apply/scope/limit) | реализовано (`runLibraryEnrichJob`) | ✅ |
| Ручное сопоставление: `POST /tracks/{id}/enrich` → кандидаты → `PATCH /tracks/{id}/metadata` | enrich (кандидаты) ✅; PATCH принимает только `title/year/genre` (игнор. artists/album/mbids/artwork_url) | ⚠️ |
| Поле `metadata_source` на каждом поле, ручные правки переживают автообогащение | нет `metadata_source`; `scope:"all"` перезапишет ручные правки | ⚠️ |
| AcoustID/fingerprint, Deezer/iTunes | аддонов нет (совпадает с «отложено» в roadmap) | ❌ (по плану) |

### 2.3. Аддон-движок ([addons.md], [ADR-0005])

| Что заявлено в доках | Реализовано в коде | Статус |
|---|---|---|
| C ABI SDK `mb.plugin`, `mb.kit`, `mb_plugin_abi` | реализовано (`mb.plugin.cppm`, `mb.kit.cppm`), **abi=3** | ✅ |
| `mb_plugin_abi = 2` (ADR-0005 §9, roadmap) | в коде и addons.md §4 — **abi=3** | ⚠️ (версионное расхождение) |
| Реестр, dlopen, enable/disable, config в БД, `configure()` | `mb.plugins` (`plugins_impl.cpp`) | ✅ |
| `GET /providers`, `PATCH /providers/{id}`, `.../config`, `.../search`, `POST /import`, `GET /packs` | реализовано | ✅ |
| «Ядро живо при падении аддона»: try-зоны, watchdog, статус `crashed`, авто-деактивация после N крашей | try/catch только для `init`/`configure`; `runOp` без try/catch; нет watchdog, нет `crashed`, нет авто-деактивации | ⚠️ |
| `runtime: process` (изоляция процессов, v2) | не реализовано (только dlopen `.so`) | ❌ (по плану «v2») |
| `formSchema` в манифесте/`Provider` | поле отсутствует в ABI/манифесте/`providerJson` | ❌ |
| Provider JSON: `formSchema`/`configSchema`/`config` (openapi) | `providerJson` отдаёт только id/name/version/capabilities/enabled/status | ⚠️ |
| Provider.status enum `[active, crashed, disabled]` (openapi) | реальные значения `active|error|disabled` | ⚠️ |
| Готовые аддоны | musicbrainz, coverart, lrclib, lastfm, urlimport, bandcamp, telegrambot, telegram(bridge), xmpp(bridge), fixtures, mock | ✅ (нет acoustid/deezer/itunes) |

### 2.4. Ingestion ([ingestion.md])

| Что заявлено в доках | Реализовано в коде | Статус |
|---|---|---|
| Конвейер: аддон → staging → валидация → cue → теги → дедуп → SQLite → обогащение → WS | реализовано (кроме WS-событий с именами из доков; реально `job`-события) | ⚠️ |
| Статусы job `queued|downloading|processing|done|failed` | реальные `queued|running|done|failed` | ⚠️ |
| Bandcamp: полный email-gate/freeDownloadPage флоу | реализован только прямой `og:audio`/`trackinfo.file.mp3-128` | ⚠️ |
| Telegram MTProto (`import.telegram` + процесс `mb-telegramd`, TDLib) | нет (совпадает с «отложено») | ❌ (по плану) |
| Upload в `data/library-uploads/` | upload сохраняет в `staging/` | ⚠️ |
| URL-импорт | аддон `urlimport` | ✅ |
| Watch-папка (inotify) | `mb.watch` + `--no-watch` | ✅ |

### 2.5. Федерация (фаза 3, [federation.md])

| Что заявлено в доках | Реализовано в коде | Статус |
|---|---|---|
| WebFinger/Actor/NodeInfo 2.1, RSA-2048, HTTP Signatures | `mb.federation` + `routeFederationPublic` | ✅ |
| inbox/outbox, Follow/Accept/Undo, allowlist | реализовано (Follow→pending, Accept best-effort, Undo) | ✅ |
| Listen/Like, троттлинг Listen (1/5 мин), аудитории now_playing | `POST /federation/publish` | ✅ |
| Входящие Create/Update/Delete (Track) | реализовано (только приём) | ✅ |
| **Отправка** Create (Track/Album/Playlist), Update/Delete | не реализовано (publish только `Listen`/`Like`) | ⚠️ |
| Подписанный доступ к аудио (approved follower) | `signedApprovedFollower` | ✅ |
| GC/квоты/provenance «своё — никогда» | `quotas`/`gc`/`provenance=local|federated:<actor>` | ✅ |
| `provenance` enum `[owner, friend, remote]` (openapi) | реально `local` / `federated:<actor>` | ⚠️ |
| Полный RBAC (роли friend/trusted, `mb.authz`) | не реализовано (явно «Осталось») | ❌ (по плану) |
| `library.visibility` (метаданные публичны по умолчанию) | нет настройки | ❌ |
| fed-клиент в mbcore, экран «Друзья» | нет | ❌ (по плану) |
| Плейлисты и их шаринг (`mb:shared`) | плейлисты сервера ✅; шаринг ❌ | ⚠️ |

### 2.6. last.fm / bridge (фаза 4, [addons.md §7/§9], [telegram-bot.md])

| Что заявлено в доках | Реализовано в коде | Статус |
|---|---|---|
| last.fm scrobble (md5) + recommend | аддон `lastfm` (scrobble/recommend) + `POST /tracks/{id}/scrobble`, `GET /recommendations` | ✅ |
| Экран «Для тебя», цепочка recommend→Bandcamp | нет экрана «Для тебя»; iOS берёт рекомендации только первого трека | ⚠️ |
| `bridge.telegram` (уведомления) | аддон `org.musicbox.bridge.telegram` (notify на Listen) | ✅ |
| `bridge.xmpp` (XEP-0118) | аддон `org.musicbox.bridge.xmpp`: лог-режим **и** реальный TCP+SASL PLAIN+bind+presence (без STARTTLS/pubsub) | ✅ (но противоречие в roadmap, см. §4) |
| Телеграм-бот (инлайн-поиск + превью) | аддон `telegrambot` + `GET /tracks/{id}/preview` + `?token=` | ✅ |

### 2.7. mbcore ([client-core.md])

| Что заявлено в доках | Реализовано в коде | Статус |
|---|---|---|
| Модели, REST-клиент, очередь, библиотека | `models.hpp`, `api.hpp`, `queue.hpp`, `library.hpp` | ✅ |
| Офлайн-менеджер (download/resume/квота/manifest) | `offline.hpp`/`offline.cpp` + C-API | ✅ |
| C-API (`mbcore.h`) + POSIX-транспорт | `capi.h`, `http_posix` | ✅ |
| WebSocket-клиент, федеративный клиент, скробблинг-клиент, контент-контракты, GL-рендерер | **нет** (в mbcore нет WS, fed-клиента, scrobble-вызова, контрактов, рендерера) | ❌ (частично «по плану», но client-core.md §1 описывает как состав mbcore) |
| SPI плеера (`player_spi.h`, `PlayerEngine`) | **нет** (iOS использует AVPlayer напрямую в Swift; SPI-заголовок отсутствует) | ⚠️ |
| `mb-common` (общие с сервером схемы/пути) | нет отдельного пакета; схемы дублируются в `models.hpp`/JSON | ⚠️ |

### 2.8. iOS ([ios.md], [ui-and-shaders.md])

| Что заявлено в доках | Реализовано в коде | Статус |
|---|---|---|
| SwiftUI-только-UI, логика в mbcore через C-API | `CoreClient` обёртка C-API; но `PlayerState` содержит аудио-логику в Swift (AVPlayer/MPRemote) | ⚠️ |
| Экраны: Библиотека/Альбом/Артист/Поиск/Плеер/Плейлисты/Друзья/Хабы/Настройки | есть Library/Album/Player/Feed/Favorites/Import/Playlists/Profile/Providers/Server/AllTracks/Connection; **нет** Артист, Поиск (`.searchable`), Друзья, Хабы, отдельного экрана настроек | ⚠️ |
| Liquid Glass-мини-плеер | `MiniPlayerView` с `.glassEffect(.regular)` | ✅ (фрагментарно) |
| Шейдеры/CustomEngine (фаза 5) | нет | ❌ (по плану) |
| Пакеты SwiftPM (`MusicBoxApp`, `MBBindings`, …) | плоская папка `ios/MusicBox/**`, без отдельных пакетов | ⚠️ |
| Локализация ru/en, String Catalogs | нет | ❌ |
| Цель iOS 26 (`project.yml`, `ui-and-shaders.md`) | `deploymentTarget 26.0`, `.glassEffect` без `if #available` | ✅ (но противоречие с roadmap «iOS 18.0») |

### 2.9. DSL / Android / Funkwhale (фазы 6–7)

| Что заявлено в доках | Реализовано в коде | Статус |
|---|---|---|
| DSL-проект `musicbox-ui-dsl`, кодоген SwiftUI/Compose | нет | ❌ (по плану) |
| Android-клиент | нет | ❌ (по плану) |
| Funkwhale-интероп, выделение `mb.fed`, выключатель в настройках | нет | ❌ (по плану) |

---

## 3. Расхождения: «доки утверждают то, чего нет в коде»

1. **Отправка федеративных `Create/Update/Delete`** ([federation.md:69-70], [ADR-0006 §2]):
   заявлена отправка `Create (Track/Album/Playlist)` и `Update/Delete`; в коде
   `POST /api/v1/federation/publish` принимает только `Listen`/`Like`, исходящий
   `Create/Update/Delete` не формируется.

2. **События `mb.events`** ([architecture.md:53], [openapi.yaml:657-660]):
   заявлены `library.updated`, `track.enriched`, `providers.changed`, `now_playing`,
   `friend_activity`, `import_complete`, `hub_updated`, `pack.updated`. В коде
   публикуются только `job`, `providers`, `provider.event`, `listen`.

3. **Формат — по содержимому** ([library.md:9,32], [ADR-0003 §1]): «расширение игнорируется,
   ffprobe для WAV/экзотики». В коде `hasAudioExtension()` фильтрует по расширению,
   `formatOf()` возвращает расширение, ffprobe не используется вовсе.

4. **Дедупликация по SHA-256** ([library.md:82-83], [ADR-0003 §5]): в коде только
   `trackExists(path)` (дедуп по пути), хэш не считается.

5. **SQLite FTS5** ([library.md:91], [architecture.md:94]): в коде `LIKE '%…%'` (`mb.db.cppm:341-351`).

6. **`import_warnings` / `needs_enrich` / `missing`** ([library.md:37-38,98-99],
   [openapi Track schema]): в схеме БД и `trackJson` этих полей/статусов нет.

7. **`provenance` enum `[owner, friend, remote]`** ([openapi.yaml:818]): в коде значения
   `local` / `federated:<actor>`.

8. **Ручная правка метаданных** ([metadata.md:129-131], [openapi `/tracks/{id}/metadata`]):
   заявлены поля `artists`, `album`, `mbids`, `artwork_url`; код принимает только
   `title`/`year`/`genre`, остальное молча игнорируется.

9. **`metadata_source` на каждом поле** ([metadata.md:45-46]): нет такой колонки/логики;
   ручные правки не защищены от перезаписи автообогащением (`scope:"all"`, overwrite=true).

10. **Изоляция аддонов** ([addons.md:132-134,217-219]): watchdog, статус `crashed`,
    авто-деактивация после N падений, `runtime: process` — не реализованы.

11. **`formSchema`** ([addons.md:311-313], [ios.md:39], [ADR-0005 §5]): поля в ABI/манифесте нет.

12. **SPI плеера `player_spi.h`/`PlayerEngine`** ([client-core.md §3], [ADR-0007]):
    заголовок/интерфейс отсутствуют; iOS работает с `AVPlayer` напрямую в Swift.

13. **`mb-common`** ([client-core.md:11], [ADR-0010 §1]): общего с сервером пакета нет.

14. **`data/library-uploads/`** ([ingestion.md:52]): upload сохраняет в `data/staging/`.

15. **`library.visibility`** ([federation.md:112]): настройки нет.

16. **`/auth/login`**, **`/library/artists/{id}`**, **`/library/years`**, **`/tracks/{id}`**,
    **`/library/organize`**, **`/packs/{id}/activate`** ([openapi.yaml]): маршрутов в коде нет.

17. **`Job.progress` как число 0..1** ([openapi.yaml:839]) против фактического `int 0..100`
    (и [metadata.md:68] «progress 0..100» — внутреннее противоречие самого openapi).

18. **`Job.status` `downloading/processing`** ([openapi.yaml:838], [ingestion.md:14]):
    фактически `running`.

---

## 4. Код делает то, чего нет в доках (или сверх доков)

1. **`GET /api/v1/healthz`** — есть в коде и server/README, отсутствует в openapi.
2. **`POST /api/v1/library/enrich`** — есть в коде и metadata.md, отсутствует в openapi.
3. **`GET /api/v1/tracks/{id}/preview`** (+ `?token=` для stream/preview) — есть в коде и
   telegram-bot.md, отсутствует в openapi.
4. **`GET /api/v1/favorites`**, **`POST/DELETE /api/v1/tracks/{id}/favorite`**,
   **`.../library/albums/{id}/favorite`**, **`.../playlists/{id}/favorite`** — отсутствуют в openapi.
5. **`GET /api/v1/plays/recent`**, **`GET /api/v1/recommendations`**, **`GET /api/v1/jobs`** —
   отсутствуют в openapi.
6. **`POST /api/v1/providers/{id}/search`**, **`GET/PATCH /api/v1/profile`** — отсутствуют в openapi.
7. **Весь блок `/api/v1/federation/*`** (`settings`, `publish`, `follow`, `activities`,
   `followers`, `queue`, `blocked`, `tracks`, `quotas`, `gc`) — отсутствует в openapi.
8. **`GET /nodeinfo/2.1`** и **`GET /federation/actors/{name}/followers`** — есть в коде,
   отсутствуют в openapi.
9. **Аддон `org.musicbox.bandcamp`** (скрейпер страниц) — есть в коде и addons.md §3a,
   но в roadmap.md:65 помечен как «отложено».
10. **Аддон `org.musicbox.bridge.telegram`** (уведомления) — реализован, но в openapi/addons.md
    как отдельная строка discovery не описан (описан класс bridge в §7).
11. **`GET /api/v1/jobs`** (список всех задач) — есть в коде; в openapi только `jobs/{id}`.

---

## 5. Устаревшие / внутренне противоречивые утверждения (с точными ссылками)

Ниже — конкретные строки `docs/roadmap.md`, где статус одной и той же вещи описан
взаимоисключающе. Реальность сверена с кодом.

### 5.1. Встроенный CUESHEET — «сделано» vs «не сделано»
- `roadmap.md:33-35` — «**Встроенный CUESHEET (инкремент, фаза 1):** парсер FLAC metadata
  block 5 …» — **в списке «Готово и проверено»**.
- `roadmap.md:58` — «Не сделано из фазы 1: **встроенный CUESHEET**, …».
- `roadmap.md:104` — «Не сделано: **встроенный CUESHEET (VORBIS_COMMENT)**».

Реальность: реализовано (`mb.cue` + `mb.library.cppm:194-203`; `library.md:53,56`).
Плюс ошибка: CUESHEET — это FLAC metadata block type 5, а **не** VORBIS_COMMENT.

### 5.2. WS-события — «не сделано» vs «сделано»
- `roadmap.md:58` — «Не сделано из фазы 1: …, **WS-события**, …».
- `roadmap.md:67-69` — «Критерий приёмки фазы 2 … закрыт серверной частью: **WS-шина `/ws`** …».
- `roadmap.md:205-214` — «**WS-шина событий (инкремент, фаза 2):** … `GET /ws` …».

Реальность: реализовано (`mb.events.cppm` + `mb.http_impl.cpp:161-173`).

### 5.3. `bridge.xmpp` — три разных статуса
- `roadmap.md:36-37` — «**bridge.xmpp — реальный транспорт …:** TCP `host:5222`, SASL PLAIN,
  resource bind, presence XEP-0118; … STARTTLS/pubsub — TODO» — **сделано** (в «Готово»).
- `roadmap.md:65` — «Отложено: Bandcamp-скрейпер, Telegram MTProto-импорт, **bridge.xmpp**,
  AcoustID/fingerprint, …» — **отложено**.
- `roadmap.md:94-97` — «**bridge.xmpp (инкремент, фаза 4):** … собирает XEP-0118 user-tune
  stanza и пишет в лог …; полный TCP+TLS+SASL-транспорт — **TODO**» — **только лог**.
- `roadmap.md:105-106` — «Фаза 4 ✅ частично — … не сделано: …, **bridge.xmpp**» — **не сделано**.

Реальность: `xmpp_addon.cpp` реализует **и** лог-режим, **и** реальный транспорт
(TCP + SASL PLAIN + resource bind + `<presence><tune>`), без STARTTLS/pubsub (что корректно
зафиксировано только в `roadmap.md:36-37` и `addons.md §7`).

### 5.4. Bandcamp — «сделано» vs «отложено»
- `roadmap.md:65` — «Отложено: **Bandcamp-скрейпер**, …».
- `addons.md:71` — таблица: `org.musicbox.bandcamp` — `import.source` (страница Bandcamp →
  staging: `og:audio` / `mp3-128`).

Реальность: `bandcamp_addon.cpp` реализует скрейпер (прямые `og:audio`/`mp3-128`).
При этом полный email-gate флоу из `ingestion.md §2` **не** реализован.

### 5.5. Now Playing — «не сделано» vs «сделано»
- `roadmap.md:59` — «Не сделано из фазы 1: …, **Now Playing (локскрин/фон) в iOS**, …».
- `roadmap.md:46-53` — MVP: «… **Now Playing (локскрин/фон/кнопки наушников)**».

Реальность: `PlayerState.swift` использует `MPNowPlayingInfoCenter` и `MPRemoteCommandCenter`
(play/pause/toggle); `UIBackgroundModes: [audio]` в `project.yml`.

### 5.6. Офлайн-менеджер mbcore — «не сделано» vs «сделано»
- `roadmap.md:59` — «Не сделано из фазы 1: …, **офлайн-менеджер в mbcore**, …».
- `client-core.md:99-100` — «Реализовано (фаза 1): `include/mbcore/offline.hpp` — `OfflineManager`,
  C-API `mbcoreOfflineDownload/List/Remove`».

Реальность: `offline.hpp`/`offline.cpp`/`capi.h` реализованы.

### 5.7. iOS-CI — «не сделано» vs «починен»
- `roadmap.md:60` — «Не сделано из фазы 1: …, **прогон iOS в CI**».
- `roadmap.md:90-93` — «**iOS-CI починен (инкремент):** … device-сборка unsigned и упаковка
  `.ipa` в артефакты».

Реальность: `.github/workflows/ci.yml` содержит `ios`-джобу (device unsigned `.ipa`).

### 5.8. Цель iOS 18.0 vs iOS 26
- `roadmap.md:91-93` — «… цель iOS 18.0 (Xcode 16.4 на раннере; Liquid Glass 26+ — через
  `if #available`)».
- `ios/project.yml` — `deploymentTarget.iOS = "26.0"`, `xcodeVersion = "26.0"`.
- `.github/workflows/ci.yml` — device-сборка `CMAKE_OSX_DEPLOYMENT_TARGET=26.0`, симулятор 18.0.
- `ui-and-shaders.md:14` — «Минимальная версия — iOS 26».
- `ios/README.md` — «iOS 26+».
- `PlayerState.swift:160` — `.glassEffect(.regular, in: .capsule)` без `if #available`.

Реальность: проект нацелен на iOS 26; запись в roadmap про «iOS 18.0» устарела.

### 5.9. `mb_plugin_abi` — 2 vs 3
- `roadmap.md:269` — «`mb_plugin_abi = 2`».
- `decisions/0005-addon-abi-and-contracts.md` §9 — «помечен `mb_plugin_abi = 2`».
- `addons.md:96` — «`mb_plugin_abi = 3`».
- `server/plugins/sdk/mb.plugin.cppm:17` — `mb_plugin_abi = 3`.

### 5.10. Фаза 1 «✅» с перечнем «не сделано» в той же записи
- `roadmap.md:55-60` — «**Фаза 1** ✅ — … Не сделано из фазы 1: …» — сам статус `✅`
  противоречит следующему за ним списку «не сделано» (часть из которого, в свою очередь,
  уже реализована — см. 5.1/5.2/5.5/5.6/5.7).

### 5.11. События шины в architecture/openapi vs addons/код
- `architecture.md:53` — события `library.updated, track.enriched, providers.changed,
  now_playing, friend_activity, import_complete, hub_updated`.
- `openapi.yaml:657-660` — `/ws` события `library.updated, track.enriched, providers.changed,
  pack.updated, import_complete; friend.now_playing, friend_activity`.
- `addons.md:277-281` и `server/README.md:50` — реальные `job/providers/provider.event/listen`.

Реальность — второй вариант; первые два устарели.

### 5.12. Прочее
- `architecture.md:94` и `library.md:91` — «SQLite … FTS5»; код использует `LIKE` (см. §3.5).
- `architecture.md:106` — «пагинация — курсорная»; фактически пагинации нет (только `limit`).
- `architecture.md:92` — «`data/cache/` … LRU, квота 20 ГБ»; код транскодирует на лету
  (ffmpeg-пайп) и **не** создаёт `data/cache/` (LRU/квота не реализованы).
- `architecture.md:96-98` — таблицы `artist_credits`, `releases`, `track_artists`, `artwork`,
  `tokens`, `users`, `principals`, `plugin_config`, `federation_*`; в схеме `mb.db.cppm` их нет
  (есть `artists/albums/tracks/track_lyrics/activities/deliveries/blocked_domains/playlists/
  playlist_items/followers/jobs/plugins/settings/quotas/favorites/plays`).
- `server/README.md:42-43` — дублированный/слипшийся текст про `data/staging` (копипаст-артефакт).
- `openapi.yaml:11` — «Пагинация: курсорная (`cursor`, `limit`, `next_cursor`)» — не реализовано.

---

## 6. Сверка маршрутов `docs/api/openapi.yaml` с реальными роутами сервера

Структурная проблема: `openapi.yaml` задаёт `servers[0].url = https://{host}/api/v1`, поэтому
все пути в спеке неявно получают префикс `/api/v1`. Для REST-маршрутов это верно, но пути
`/ws`, `/.well-known/*`, `/federation/*` в реальном сервере находятся **без** `/api/v1`
(`routeFederationPublic`/WS-апгрейд обрабатываются до `/api/v1`). Спек таким образом описывает
их по неверным адресам (`/api/v1/ws`, `/api/v1/.well-known/…`, `/api/v1/federation/…`).

### 6.1. Совпадения (маршрут и метод есть и там, и там)

| openapi | Код | Примечание |
|---|---|---|
| `GET /library/albums` | `routeCore` | код: только `sort`; нет `year/genre/cursor/limit` |
| `GET /library/albums/{id}` | `routeCore` | ✅ |
| `GET /library/artists` | `routeCore` | код: без `sort/cursor/limit`, нет `album_count` |
| `GET /library/tracks` | `routeCore` | код: только `limit` (1..500), нет `filter/cursor` |
| `GET /search` | `routeCore` | ответ: код `{"items":[...tracks]}` vs спек `{albums,artists,tracks}` |
| `GET /tracks/{id}/stream` | `routeCore` | ✅ (200/206/401/403/404/416) |
| `GET /tracks/{id}/lyrics` | `routeCore` | ✅ |
| `POST /tracks/{id}/scrobble` | `routeMedia` | ✅ (202/404; +400 на неверный event) |
| `PATCH /tracks/{id}/metadata` | `routeCore` | код: только `title/year/genre` |
| `POST /tracks/{id}/enrich` | `routeMedia` | ✅ (202 Job) |
| `GET /artwork/{id}` | `routeCore` | код игнорирует `?size=` |
| `GET /playlists` | `routeMedia` | ответ голым массивом (см. §6.3 про mbcore) |
| `POST /playlists` | `routeMedia` | ✅ 201 |
| `GET /playlists/{id}` | `routeMedia` | ✅ |
| `PUT /playlists/{id}` | `routeMedia` | ❌ метод: в коде **`PATCH`**, а не `PUT` |
| `DELETE /playlists/{id}` | `routeMedia` | ✅ 204 |
| `POST/DELETE /playlists/{id}/items` | `routeMedia` | ✅ 204 |
| `POST /upload` | `routeMedia` | ✅ 202 (код: только `files`; `album_hint`/`in_place` нет) |
| `POST /import` | `routeMedia` | ✅ 202/404 (+409 на выключенный источник) |
| `GET /jobs/{id}` | `routeMedia` | ✅ |
| `POST /library/scan` | `routeCore` | ❌ ответ: код 200 + ScanStats, спек 202 + Job |
| `GET /providers` | `routeMedia` | ❌ ответ: код `{"items":[...]}`, спек голый массив |
| `PATCH /providers/{id}` | `routeMedia` | ✅ |
| `GET/PATCH /providers/{id}/config` | `routeMedia` | ✅ |
| `GET /packs` | `routeCore` | ✅ |
| `GET /ws` | `mb.http_impl.cpp` | ✅ функционально; но путь в спеке `/api/v1/ws` ≠ реальный `/ws` |
| `GET /.well-known/webfinger` | `routeFederationPublic` | ✅ (путь без `/api/v1`) |
| `GET /.well-known/nodeinfo` | `routeFederationPublic` | ✅ |
| `GET /federation/actors/{name}` | `routeFederationPublic` | ✅ |
| `POST /federation/actors/{name}/inbox` | `routeFederationPublic` | ✅ (и shared `/federation/inbox`) |
| `GET /federation/actors/{name}/outbox` | `routeFederationPublic` | ✅ |

### 6.2. Маршруты в openapi, отсутствующие в коде

| openapi | Примечание |
|---|---|
| `POST /auth/login` | нет роута (авторизация — фиксированный Bearer-токен) |
| `GET /library/artists/{id}` | нет роута (артист без деталей) |
| `GET /library/years` | нет роута (фасеты не реализованы) |
| `GET /tracks/{id}` | нет роута (трек только внутри альбома/списков) |
| `POST /library/organize` | нет роута |
| `POST /packs/{id}/activate` | нет роута (паки — только чтение манифестов) |

### 6.3. Маршруты в коде, отсутствующие в openapi

| Код | Примечание |
|---|---|
| `GET /api/v1/healthz` | есть в server/README и architecture.md §8 |
| `POST /api/v1/library/enrich` | есть в metadata.md |
| `GET /api/v1/tracks/{id}/preview` | есть в telegram-bot.md |
| `POST/DELETE /api/v1/tracks/{id}/favorite` | favorites |
| `POST/DELETE /api/v1/library/albums/{id}/favorite` | favorites |
| `POST/DELETE /api/v1/playlists/{id}/favorite` | favorites |
| `GET /api/v1/favorites` | favorites |
| `GET /api/v1/plays/recent` | история |
| `GET /api/v1/recommendations` | рекомендации |
| `GET /api/v1/jobs` | список задач (в спеке только `jobs/{id}`) |
| `POST /api/v1/providers/{id}/search` | discovery |
| `GET/PATCH /api/v1/profile` | профиль владельца |
| `GET/PATCH /api/v1/federation/settings` | аудитория now_playing |
| `POST /api/v1/federation/publish` | Listen/Like |
| `POST /api/v1/federation/follow` | подписка на внешний актор |
| `GET /api/v1/federation/activities` | диагностика |
| `GET/PATCH /api/v1/federation/followers` | allowlist |
| `GET /api/v1/federation/queue` | очередь доставки |
| `GET/POST /api/v1/federation/blocked` | блок-лист |
| `POST /api/v1/federation/tracks` | семя federated-трека |
| `GET/PATCH /api/v1/federation/quotas` | квоты |
| `POST /api/v1/federation/gc` | GC |
| `GET /nodeinfo/2.1` | документ NodeInfo (в спеке только discovery) |
| `GET /federation/actors/{name}/followers` | коллекция подписчиков |

### 6.4. Клиент-серверный контракт: playlists

- Сервер `GET /api/v1/playlists` (`mb.http_media_impl.cpp:374-387`) возвращает **голый JSON-массив**.
- `mbcore::ApiClient::playlists()` (`core/src/api.cpp:208-219`) парсит `j.at("items")` —
  на массиве это бросает `type_error` → весь вызов заканчивается ошибкой `bad json`.
- C-API `mbcorePlaylists` и Swift `CoreClient.playlists()` зависят от того же парсинга,
  поэтому экран плейлистов в iOS не получит данные от реального сервера без правки.
- `openapi.yaml:364-374` описывает ответ как массив (т.е. совпадает с сервером, но не с mbcore).

---

## 7. Приоритизированные выводы

**Блокер уровня контракта (требует правки кода):**
- `GET /api/v1/playlists` (массив) vs `mbcore::ApiClient::playlists()` (`items`) — клиент и сервер
  не совместимы на этом эндпоинте.

**Документация, которую надо чинить в первую очередь (вводит в заблуждение):**
- `docs/roadmap.md` — противоречивые статусы (CUESHEET, WS, bridge.xmpp, Bandcamp, Now Playing,
  офлайн-менеджер, iOS-CI, ABI v2/v3, цель iOS 18 vs 26).
- `docs/api/openapi.yaml` — сильно отстал от реального API (отсутствует большинство
  реализованных маршрутов и присутствуют нереализованные); неверные `servers.url` для `/ws`
  и федерации; `PUT` vs `PATCH` плейлистов; `progress` 0..1 vs 0..100.
- `docs/architecture.md` §3/§5 — несуществующие события `mb.events` и таблицы БД.

**Архитектурные заявления, которые не подтверждаются кодом (важно для «модульности/идеала»):**
- изоляция падающих аддонов (watchdog/crashed/авто-деактивация/`runtime: process`);
- `formSchema`/динамический экран «Добавить музыку»;
- FTS5, дедуп по SHA-256, формат-детект по содержимому, `import_warnings`/`needs_enrich`/`missing`;
- `metadata_source` и защита ручных правок;
- SPI плеера `PlayerEngine` и `mb-common`;
- отправка федеративных `Create/Update/Delete`.

**Что соответствует докам (опорные точки):** серверное ядро (скан/Range/транскод), внешний и
встроенный CUESHEET, аддон-SDK и примеры аддонов, generic-конвейер метаданных, staging-импорт,
inotify-watch, персистентные jobs, WS-шина `job/providers/provider.event/listen`, федеративный
приём (WebFinger/Actor/NodeInfo/HTTP Signatures/inbox/Create-Update-Delete-Track/allowlist/
доставка/квоты/GC/подписанный стрим), last.fm и bridge-аддоны, mbcore/C-API/офлайн-менеджер,
iOS-каркас с Now Playing.
