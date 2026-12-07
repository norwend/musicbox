# musicbox-server

Серверное ядро MusicBox (фаза 1 роадмапа): скан библиотеки (TagLib), SQLite,
REST API и Range-стриминг.

## Сборка

```sh
nix develop path:$PWD/infra#server -c bash -c \
  'cmake -S server -B build/server -G Ninja && cmake --build build/server'
```

Требования вне nix: GCC ≥ 15 (или Clang ≥ 19 + libc++), CMake ≥ 3.28, Boost.Beast,
SQLite3, TagLib, nlohmann/json.

## Запуск

```sh
scripts/make-fixtures.sh                     # тестовые файлы (ffmpeg)
./build/server/musicbox-server \
  --library tests/fixtures/music \
  --data build/test-data \
  --plugins build/plugins \
  --staging build/staging \
  --port 18080
```

Токен по умолчанию — `musicbox-dev` (`--no-auth` отключает авторизацию для dev).
`--plugins DIR` — каталог аддонов (`.so`, ABI `mb.plugin`); `--staging DIR` — каталог импорта
(по умолчанию `data/staging`; аддоны кладут туда файлы, сервер их индексирует).
`--packs DIR` — каталог клиентских паков (default `data/packs`).
Конфигурация провайдеров (MusicBrainz/CAA/LRCLIB/last.fm/Telegram) живёт в аддонах:
она хранится в SQLite и задаётся через `PATCH /api/v1/providers/{id}/config` —
ядро знает только capability-имена.
`--instance HOST` — включить федерацию (`@actor@HOST`), публичные WebFinger/Actor/NodeInfo;
`--actor NAME` — имя локального актора (default `me`);
`--public-url URL` — публичный URL инстанса (default `https://HOST`).
Ключи актора (RSA-2048) создаются в `data/federation/` при включённой федерации.
Внешние `.cue` рядом с аудио обрабатываются при скане: ffmpeg режет их на треки в `data/split`.
Библиотека индексируется при старте; файлы, добавленные после старта, подхватываются
inotify-watch (дебаунс 1 с → автоскан) — отключить: `--no-watch`.
(по умолчанию `data/staging`; аддоны кладут туда файлы, сервер их индексирует). Пустой/несуществующий каталог
допустим.

## SQLite

БД `data/musicbox.db` открывается в режиме WAL (ASYNC-6): при работе сервера рядом
появляются `musicbox.db-wal` и `musicbox.db-shm` — это штатные файлы, удалять их при
живом сервере нельзя. При открытии выставляются `PRAGMA busy_timeout=5000` и
`PRAGMA synchronous=NORMAL`; миграции и резервные копии учитывают `-wal`/`-shm`
(для консистентной копии БД сервер лучше остановить).

## API (фаза 1)

| Метод | Путь | Описание |
|---|---|---|
| GET | `/api/v1/healthz` | живость (без авторизации) |
| GET | `/ws` | WebSocket-шина событий: job/providers/provider.event/listen; токен через `?token=` |
| GET | `/api/v1/library/albums?sort=year|artist|title|added` | альбомы |
| GET | `/api/v1/library/albums/{id}` | альбом с треками |
| GET | `/api/v1/library/artists` | исполнители |
| GET | `/api/v1/library/tracks` | все треки (limit, default 100) |
| GET | `/api/v1/search?q=` | поиск (title/artist/album) |
| GET | `/api/v1/tracks/{id}/stream` | аудио: Range (206), ETag/If-Range; `?fmt=alac\|aac256\|aac128` — транскод (chunked, без перемотки) |
| GET | `/api/v1/tracks/{id}/preview?fmt=m4a\|mp3&token=…` | 10-секундное превью трека: кэш в `data/preview`, `fmt` по умолчанию `m4a`, отдача с `Cache-Control: public, max-age=3600` |
| POST | `/api/v1/library/scan` | пересканировать корни |
| POST | `/api/v1/library/enrich` | авто-теги: фоновый job применения метаданных аддонов к БД; тело опционально `{"apply":"tags\|covers\|lyrics\|all","scope":"missing\|all","limit":N}` (default `tags/missing/50`, max 500) → `202 {"id","status":"queued","kind":"enrich"}` |
| GET | `/api/v1/providers?capability=` | реестр аддонов |
| PATCH | `/api/v1/providers/{id}` | включить/выключить аддон (`{"enabled": true}`) |
| GET | `/api/v1/providers/{id}/config` | конфиг аддона (`{"config": {...}\|null}`) |
| PATCH | `/api/v1/providers/{id}/config` | конфиг аддона (`{"config": {...}}` → `configure()`) |
| POST | `/api/v1/providers/{id}/search` | вызвать `metadata_search` аддона |
| POST | `/api/v1/import` | импорт: `{"source","params"}` → job (202) |
| GET | `/api/v1/jobs/{id}` | статус/результат задачи (персистентны в SQLite) |
| GET | `/api/v1/artwork/{album_id}` | обложка альбома (JPEG, после обогащения) |
| GET | `/api/v1/tracks/{id}/lyrics` | тексты (plain + synced LRC) из LRCLIB; кэш `track_lyrics` (заполняется `library/enrich`), при промахе — запрос к провайдеру |
| GET | `/api/v1/packs` | клиентские паки (манифесты из `--packs`) |
| GET/POST | `/api/v1/playlists` | список / создание плейлистов |
| GET/PATCH/DELETE | `/api/v1/playlists/{id}` | плейлист с треками / правка / удаление |
| POST/DELETE | `/api/v1/playlists/{id}/items` | добавить/убрать треки (`track_ids[]`, 204) |
| GET | `/api/v1/favorites` | избранное по видам: `{"tracks":[...],"albums":[...],"playlists":[...]}` |
| POST/DELETE | `/api/v1/tracks/{id}/favorite` | добавить/убрать трек в избранное (204; нет трека → 404) |
| POST/DELETE | `/api/v1/library/albums/{id}/favorite` | добавить/убрать альбом в избранное (204; нет альбома → 404) |
| POST/DELETE | `/api/v1/playlists/{id}/favorite` | добавить/убрать плейлист в избранное (204; нет плейлиста → 404) |
| GET | `/api/v1/plays/recent?limit=` | недавние прослушивания `{"items":[{"track", "played_at"}]}` (дедуп по треку; default 20, clamp 1..50) |
| GET | `/api/v1/profile` | профиль владельца: `{"display_name","actor","instance"}` (display_name по умолчанию — имя актора) |
| PATCH | `/api/v1/profile` | имя владельца (`{"display_name":"..."}`, непустая строка 1..100 символов; иначе 400) |
| POST | `/api/v1/upload` | загрузка файлов (multipart, до 512 МБ) → job: staging + скан |
| POST | `/api/v1/tracks/{id}/scrobble` | событие воспроизведения → аддоны `scrobble` (≥50%) + история прослушиваний |
| GET | `/api/v1/recommendations` | карточки рекомендаций от аддонов `recommend` |
| GET | `/.well-known/webfinger` | WebFinger: `acct:actor@instance` → актор (при `--instance`) |
| GET | `/.well-known/nodeinfo` | NodeInfo discovery 2.1 |
| GET | `/nodeinfo/2.1` | NodeInfo документ (софт/версия/статистика) |
| GET | `/federation/actors/{name}` | ActivityPub Actor (`application/activity+json`) |
| GET | `/federation/actors/{name}/followers` | коллекция подписчиков |
| POST | `/federation/inbox` | inbox инстанса (HTTP Signature обязательна) |
| POST | `/federation/actors/{name}/inbox` | персональный inbox актора |
| GET | `/federation/actors/{name}/outbox` | исходящие активности (OrderedCollection) |
| POST | `/api/v1/federation/publish` | опубликовать `Listen`/`Like` (Bearer) с доставкой подписчикам |
| GET/PATCH | `/api/v1/federation/followers` | список подписчиков и одобрение (allowlist) |
| GET | `/api/v1/federation/queue` | состояние очереди доставки (диагностика) |
| GET/POST | `/api/v1/federation/blocked` | блок-лист доменов |
| GET | `/api/v1/federation/settings` | аудитория «сейчас играет» (`now_playing_audience`) |
| PATCH | `/api/v1/federation/settings` | аудитория `now_playing_audience`: `public\|followers\|off` |
| POST | `/api/v1/federation/tracks` | семя federated-трека (`{"actor","size_bytes","track"}`) → 201 (плейсхолдер до Create(Track)) |
| GET | `/api/v1/federation/quotas` | квоты акторов (`{"items":[{"actor","max_bytes"}]}`) |
| PATCH | `/api/v1/federation/quotas` | задать квоту актора (`{"actor","max_bytes"}`) |
| POST | `/api/v1/federation/gc` | GC: удаляет federated-треки сверх квоты актора; `local` — никогда |
| GET | `/api/v1/jobs` | список задач |

Ошибки — RFC 7807 (`application/problem+json`), авторизация — `Authorization: Bearer <token>`.
Исключение для медиа: `GET /api/v1/tracks/{id}/stream` и `.../preview` принимают токен
в query (`?token=<token>`), если заголовка Authorization нет, — это нужно клиентам,
которые не умеют передавать заголовки (например, Telegram-бот). Для остальных API
query-токен не действует. Подписанный доступ федерации (HTTP Signature) к stream/preview
сохраняется.

Проект документации: [../docs/architecture.md](../docs/architecture.md),
[../docs/api/openapi.yaml](../docs/api/openapi.yaml), [../docs/roadmap.md](../docs/roadmap.md).
