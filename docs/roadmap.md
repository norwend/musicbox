# Roadmap

Приоритеты пользователя (v3 фидбека): ① стриминг MP3/FLAC/… + cue-разделение FLAC;
② метаданные + загрузка + аддон-движок; ③ федерация; ④ last.fm; ⑤ шейдеры; ⑥ DSL для UI.
Сквозное требование: соответствие HIG/Liquid Glass (iOS 26/27) у всех экранов с фазы 1.
Оценки — грубые, «человеко-недели одного разработчика», без учёта iOS-полировки сверх плана.

> **Feature-freeze (ревизия 2026-12-05).** Заморожены только «экстра» за пределами основной
> функциональности: фаза 5 (шейдеры/CustomEngine/FFT/EQ), фаза 6 (хабы/DSL/Android),
> фаза 7 (Funkwhale-интероп) и опциональные дорогие дополнения (HLS-лесенка и пр.).
> Прослушивание музыки (экран плеера, мини-плеер, Now Playing, очередь, управление
> воспроизведением) и стриминг (серверный `stream`/Range/транскод) — **основная
> функциональность**: их чиним и полируем, feature-freeze на них не распространяется.

| Фаза | Содержание | Критерий приёмки | Оценка |
|---|---|---|---|
| **0. Проектирование** | этот репозиторий: доки, ADR, OpenAPI; далее — spike модулей, Nix/CI | spike собирается (или fallback в ADR-0001) | сделано (код — след. шаг) |
| **1. Стриминг-ядро** (пр.①) | сервер: скан хаотичной библиотеки всех форматов, cue (внешний/встроенный, одно-/мультифайловый), SQLite, REST, стрим original+ALAC+AAC с Range, токен; `mbcore`: сеть, репозиторий, очередь, офлайн; iOS: SwiftUI-UI + AVPlayer + Now Playing; CI без Mac | любой трек из «разбросанной» коллекции играет на телефоне через интернет; cue-альбомы разбиты; сортировка по исполнителю/альбому/году; UI уже Liquid Glass | 8–12 |
| **2. Аддоны + метаданные + загрузка** (пр.②) | C-ABI SDK, реестр, контент-контракты, паки, discovery-протокол; аддоны: MusicBrainz/AcoustID/CAA/LRCLIB, Bandcamp, Telegram-импорт (TDLib), upload/watch; ручное сопоставление метаданных; плейлисты; офлайн-политика | новый аддон на сервере появляется в телефоне без обновления приложения; неизвестные файлы обогащаются обложками/тегами/текстами | 6–10 |
| **3. Федерация** (пр.③) | [federation.md](federation.md) §6–8: акторы, WebFinger, HTTP-подписи, Follow/Accept/Undo, Listen, Like, Create/Update/Delete, NodeInfo, allowlist; аудитории «now playing»; RBAC+квоты+GC; шаринг плейлистов; подписанный доступ к аудио; fed-клиент в `mbcore`; экран «Друзья» | два сервера друзей обмениваются «сейчас играет» и плейлистами; аудио наружу не утекает; GC соблюдает «своё — никогда» | 8–12 |
| **4. last.fm + bridge** (пр.④) | референс-аддон scrobble+recommend (экран «Для тебя», цепочка recommend→Bandcamp); аддоны `bridge.telegram`, `bridge.xmpp` (XEP-0118) | скробблинг идёт; друзья видят «сейчас слушает» в XMPP-клиентах; ядро не тронуто (всё аддонами) | 3–5 |
| **5. Шейдеры** (пр.⑤) | 🚫 FEATURE-FREEZE — CustomEngine (AVAudioEngine: FFT-тап, кроссфейд, EQ); шейдер-паки плеера («линзинг», FFT-частицы, палитра k-means) на OpenGL ES 3.0/GLSL — общие с Android; прототип фонов экранов Альбома/Артиста | 60 fps; reduceMotion/Low Power fallback | 4–6 |
| **6. Хабы + DSL + Android** (пр.⑥) | 🚫 FEATURE-FREEZE — хабы ([federation.md](federation.md) §9); отдельный проект DSL: кодоген SwiftUI (dogfood) → Compose; Android-клиент (Material 3 Expressive) на том же `mbcore` | один DSL описывает UI; `mbcore` один на обе платформы | 8+ |
| **7. Самая последняя: Funkwhale-интероп + выделение библиотеки** | 🚫 FEATURE-FREEZE — выделение `mb.fed` в отдельную библиотеку (границы заложены с фазы 3); урезанная поддержка инстансов Funkwhale: подписка на публичные библиотеки/каналы, импорт и стриминг их `Audio` по их правилам (Follow→Accept→подписанный fetch); **выключатель в настройках** | подключил Funkwhale-под — его публичные библиотеки играют у меня; выключатель реально выключает | 4–6 |

Опционально/на потом (не в фазах; 🚫 FEATURE-FREEZE): Мастодон-интероп (односторонние Listen-посты, фаза 5+),
HLS-лесенка, многопользовательность, ListenBrainz, `bridge.matrix`, интеграционные тесты против
локального Funkwhale.

## Статус реализации

**Готово и проверено (коммиты, сборка, тесты):**

- **Телеграм-бот (аддон, инкремент фазы 4, вместо XMPP-скрейпера):** `org.musicbox.telegrambot`
  (capability `bot.telegram`) — инлайн-поиск `@musicbox-server-bot <имя>`: long-poll `getUpdates`,
  `inline_query` → поиск `/api/v1/search` → `answerInlineQuery` типом `audio` (10-сек превью +
  кнопка «Открыть на сервере»). Серверная поддержка: `GET /api/v1/tracks/{id}/preview?fmt=m4a|mp3`
  (ffmpeg-превью 10 с, кэш `data/preview/`) и авторизация `?token=` для `stream`/`preview`.
  Конфиг провайдера: `token`, `server_url`, `server_token`, `public_url`. Детали — `docs/telegram-bot.md`.
- **Встроенный CUESHEET (инкремент, фаза 1):** парсер FLAC metadata block 5 в `mb.cue` +
  пайплайн сплита в сканере (внешний `.cue` приоритетнее); позиции треков stream-relative
  (CD lead-in ~2 с не входит); тесты генерацией CUESHEET-блока.
- **bridge.xmpp — реальный транспорт (инкремент, фаза 4):** TCP `host:5222`, SASL PLAIN,
  resource bind, presence XEP-0118; лог-режим без кредов; STARTTLS/pubsub — TODO. См. `docs/addons.md`.
- **Профиль владельца — сервер + mbcore/C-API (инкремент):** `GET/PATCH /api/v1/profile`
  (`{"display_name","actor","instance"}`); `display_name` живёт в таблице `settings`
  (ключ `profile.display_name`, default — `--actor`), пустое/длиннее 100 символов → 400.
  В `mbcore` — `Profile` + `profile()/profileSet()` (PATCH через HttpRequest), в C-API —
  `mbcoreProfile/mbcoreProfileSet`. Юнит-тесты парсинга, PATCH-тела, 500 и C-API через
  loopback; E2E `== профиль` (GET → PATCH «DJ Test» → GET → пустая строка 400).
  Далее: экран профиля в iOS (имя владельца) — отдельным инкрементом.

**MVP-связка клиента с сервером (iOS):** экран «Подключение» (адрес+токен, онбординг),
TabView (Лента/Избранное/Сервер) с Liquid Glass-мини-плеером над tab bar, библиотека →
альбом → плеер, избранное с сердечками (треки/альбомы/плейлисты), «Недавно прослушанные»
и «Рекомендации» в Ленте, импорт файлов извне (fileImporter → upload → job-поллинг),
управление аддонами (тумблеры + конфиги), Now Playing (локскрин/фон/кнопки наушников).
Для этого в mbcore/C-API добавлены: tracks/playlists/providers/setEnabled, favorites/
favoriteSet/playsRecent, upload/job, recommendations; на сервере — /library/tracks,
favorites, plays/recent. Сборка Swift — в macOS-CI (unsigned .ipa в артефактах).

- **Фаза 1** ✅ — сервер: модули `mb.core/db/library/http`, скан TagLib, SQLite, REST,
  Range-стриминг (бит-в-бит, sha256 в E2E), ETag/If-Range, upload; `mbcore` (API/очередь/транспорт)
  + C-API; SwiftUI-каркас (библиотека/альбом/плеер, буферизация 15 с, обложки AsyncImage).
  Не сделано из фазы 1: UI-переключатель сортировки.
  (встроенный CUESHEET, WS-шина `/ws`, Now Playing в iOS, офлайн-менеджер в mbcore и iOS-CI —
  реализованы позднее, см. инкременты ниже.)
- **Фаза 2** ✅ по инфраструктуре и аддонам — SDK (ABI v3), реестр (dlopen/enable/persist),
  задачи (SQLite write-through), staging-импорт, паки, discovery (`/providers`);
  аддоны: `musicbrainz`, `coverart` (CAA), `lrclib`, `lastfm` (scrobble+recommend),
  `urlimport` (прямые ссылки → staging), `bridge.telegram`. Ядро — generic-конвейеры.
  Отложено: Telegram MTProto-импорт (TDLib), AcoustID/fingerprint,
  авто-применение тегов (merge/needs_enrich), офлайн-политика,
  полный Bandcamp email-gate флоу (скрейпер страниц реализован — `org.musicbox.bandcamp`).
  **Критерий приёмки фазы 2 («новый аддон в телефоне без обновления») закрыт серверной
  частью:** WS-шина `/ws` (`job`/`providers`/`provider.event`/`listen`); остаётся
  клиентский discovery-UI (подписка iOS на live-события).
- **Фаза 3** ✅ ядро федерации — WebFinger/Actor/NodeInfo 2.1, RSA-2048, HTTP Signatures,
  inbox/outbox, Follow/Accept/Undo, Listen/Like, входящие Create/Update/Delete (Track),
  allowlist, блок-лист, персистентная очередь
  доставки с бэкоффом, троттлинг Listen, аудитории now_playing (`public/followers/off`),
  provenance/квоты/GC («своё — никогда»);
  E2E двух инстансов (включая Create/Update/Delete и подписанный стрим). Не сделано: полный RBAC с ролями
  (friend/trusted), fed-клиент в `mbcore`,
  экран «Друзья».
- **Плейлисты (сервер, инкремент фазы 2):** таблицы `playlists`/`playlist_items`
  (позиция, FK-каскады), API по контракту OpenAPI: `GET/POST /playlists`
  (name/description/visibility), `GET/PATCH/DELETE /playlists/{id}`,
  `POST/DELETE /playlists/{id}/items` (`track_ids[]`, 204). E2E: создать → добавить 2 трека
  → track_count=2 → rename → убрать трек → удалить → 404. Клиент (mbcore/iOS) и шаринг
  `mb:shared` (фаза 3) — следующими инкрементами.
- **Транскодинг ALAC/AAC (инкремент, фаза 1):** `?fmt=alac|aac256|aac128` в стриме —
  ffmpeg-пайп в сокет: ALAC = fragmented MP4 (`-movflags +frag_keyframe+empty_moov`),
  AAC = ADTS (`-b:a 256k/128k`), ответ chunked без Content-Length (перемотка для
  транскодов не поддерживается — original по-прежнему с Range/ETag); `playable_formats`
  в JSON треков = `[original, alac, aac256, aac128]`, неизвестный fmt → 400. E2E: aac128
  начинается с ADTS-sync 0xFF, alac — с `ftyp`, bad fmt → 400.
- **iOS-CI починен (инкремент):** nlohmann через `brew --prefix nlohmann-json`,
  mbcore двумя слайсами (device + `iphonesimulator`), цель iOS 26.0 (Liquid Glass нативно),
  авто-выбор симулятора, device-сборка unsigned
  и упаковка `.ipa` в артефакты.
- **bridge.xmpp (инкремент, фаза 4):** аддон `org.musicbox.bridge.xmpp` — собирает
  XEP-0118 user-tune stanza, пишет в лог (событие `notify` при Listen) и реализует
  реальный транспорт TCP `host:5222` + SASL PLAIN + resource bind + `<presence><tune>`;
  STARTTLS/pubsub — TODO (нужен живой Jabber-сервер). E2E: включение → publish Listen →
  в логе `xmpp tune: <title>Alpha</title>`.
- **Cue-разделение FLAC (инкремент, фаза 1):** модуль `mb.cue` — парсер внешних
  `.cue` (одно-/мультифайловый: FILE-секции, TRACK/TITLE/PERFORMER, INDEX 01; INDEX 00 —
  pregap). Сканер собирает cue-листы, «занимает» описанные файлы (целиком не импортируются),
  режет их ffmpeg (`-ss`/`-t` по таймкодам, `-map_metadata -1`, flac, теги из cue) в
  `data/split` с детерминированными именами (повторный скан — без перекодирования);
  при сбое ffmpeg — fallback: файл целиком + warning. Юнит-тест парсера (`mb-cue-tests`)
  и E2E: Cue Album = 3 трека, стрим 206. Встроенный CUESHEET (FLAC metadata block 5) сделан — см. выше.
- **Фаза 4** ✅ частично — last.fm-аддон (scrobble с md5-подписью, рекомендации),
  `bridge.telegram` и `bridge.xmpp` (лог + реальный TCP-транспорт); не сделано: экран
  «Для тебя» и цепочка recommend→импорт.
- **Фазы 5–7** — 🚫 FEATURE-FREEZE (вне основной функциональности): не начаты — шейдеры/CustomEngine, хабы+DSL+Android, Funkwhale-интероп.

**Остаток по приоритетам:** Telegram MTProto-импорт и AcoustID/fingerprint (фаза 2),
fed-клиент + UI «Друзья» (фаза 3), экран «Для тебя» + цепочка recommend→импорт (фаза 4);
фазы 5–7 — 🚫 FEATURE-FREEZE.

### Журнал инкрементов

- **Ревизия и feature-freeze (2026-12-05):** сверены docs ↔ код (см. `docs/audit/*`, сводка —
  `docs/audit/report.md`). Заморожены как «экстра» вне основной функциональности: фазы 5–7
  (шейдеры/CustomEngine/FFT/EQ, хабы/DSL/Android, Funkwhale-интероп) и опциональные
  HLS-лесенка/Мастодон/ListenBrainz/`bridge.matrix`/многопользовательность. Прослушивание
  (плеер/мини-плеер/Now Playing/очередь/управление) и стриминг (stream/Range/транскод) —
  основные, не замораживаются. Исправлены устаревшие/противоречивые статусы: встроенный
  CUESHEET, WS-шина `/ws`, `bridge.xmpp`, Bandcamp-скрейпер, Now Playing, офлайн-менеджер,
  iOS-CI, `mb_plugin_abi` 2→3, цель iOS 18→26.

- **Ревизия: фиксы основной функциональности (2026-12-05):** по итогам аудита
  (`docs/audit/report.md`) реализованы и прошли ревью §core C1–C28 и §ui U1–U23:
  безопасность (fork/execv вместо shell, SSRF-guard, try/catch detached-потоков, таймауты),
  модульность (MetadataCandidate-контракт, mb.federation без зависимостей ядра, ABI
  httpRequest, formSchema/статус-модель аддонов), API/mbcore (playlists raw-array,
  C-API избранное/рекомендации/обложки/scrobble/очередь/лирика/паки/квоты), iOS
  (CoreClient→actor, «Swift — только UI», плеер с очередью/синхронными LRC/автопереходом,
  Now Playing, Liquid Glass/HIG, Поиск/Артист, доступность/локализация). Сборка/ctest/e2e
  зелёные, `git diff --check` чист.

- **MVP: загрузка файлов извне через mbcore (инкремент, под iOS-экран импорта):**
  в `mbcore` `ApiClient::upload(filename, data)` — `POST /api/v1/upload`
  (multipart/form-data, boundary `mbcore-<таймстамп>-<счётчик>`, поле `files`,
  `Content-Type: application/octet-stream`; data — сырые байты, `\0` внутри допустим;
  filename передаётся как есть — путь санитизирует сервер), ответ 202 →
  `UploadJob{id,status}`; `ApiClient::job(id)` — `GET /api/v1/jobs/{urlEncode(id)}` →
  `Job{id,kind,status,progress,log,result_json,error}` (result — объект/массив сырым
  JSON или строка, log — массив строк). C-API `mbcoreUpload(filename, data, data_len)`
  → `{"id","status"}`, `mbcoreJobGet(job_id)` → JSON задачи в формате сервера
  (result объект — как есть, строка — строкой, result/error опускаются пустыми;
  ошибки — NULL + out_err). Тесты: юниты mbcore (FakeHttp-ловушка POST
  `/api/v1/upload`: boundary в `Content-Type`, `name="files"`, `filename`, байты тела;
  парс 202/job с log/result; мини-HTTP-сервер для C-API: data_len=0 и passthrough job).
- **MVP: избранное и недавно прослушанное (инкремент):** таблицы `favorites`
  (`kind` + `item_id`, PK, `created`) и `plays` (`track_id` FK ON DELETE CASCADE,
  `position`, `played_at`) в `mb.db`; методы `Db::addFavorite/removeFavorite/isFavorite/
  favoriteIds` (ORDER BY created DESC), `recordPlay`, `recentPlays(limit)` (дедуп по
  `track_id` через `MAX(played_at)`, `GROUP BY ... ORDER BY MAX(played_at) DESC LIMIT ?`).
  API (Bearer): `GET /api/v1/favorites` → `{"tracks":[trackJson…],"albums":[albumJson…],
  "playlists":[playlistJson…]}` (id из `favoriteIds(kind)`, удалённые id пропускаются);
  переключатели `POST/DELETE /api/v1/tracks/{id}/favorite`,
  `/api/v1/library/albums/{id}/favorite`, `/api/v1/playlists/{id}/favorite` (204,
  несуществующий объект → 404; повторное добавление идемпотентно — INSERT OR IGNORE);
  `GET /api/v1/plays/recent?limit=` (default 20, clamp 1..50). `POST /tracks/{id}/scrobble`
  пишет play в историю при `event=="play"` и `position <= 1`, а также при
  `event=="complete"` (повторы допустимы — recentPlays дедуплицирует). В `mbcore`:
  `ApiClient::favorites` (`Favorites{tracks,albums,playlists}`), `favoriteSet(kind,id,on)`
  (мапа kind→путь, POST при on=true / DELETE при on=false, `HttpRequest::method`),
  `playsRecent(limit)` (`RecentPlay{track,played_at}`); C-API `mbcoreFavorites/
  mbcoreFavoriteSet/mbcorePlaysRecent` (JSON `{"tracks","albums","playlists"}` /
  `{"status":"updated"}` / `{"items":[{"track","played_at"}]}`, при ошибке NULL + out_err).
  Тесты: юниты mbcore (FakeHttp-ловушка method: POST с пустым телом и DELETE для
  `/api/v1/tracks/1/favorite`; мини-HTTP-сервер для C-API) и E2E-секция
  favorites/plays в [scripts/e2e-plugins.sh](../scripts/e2e-plugins.sh): favorite
  трека/альбома/плейлиста → GET /favorites с Alpha → DELETE трека → без Alpha,
  scrobble `play` → `plays/recent` с Alpha, `limit=1` → ровно 1 item.
- **MVP: данные для iOS-клиента (tracks/playlists/providers, инкремент):** серверный
  `GET /api/v1/library/tracks` (Bearer; `?limit=` default 100, clamp 1..500, не-число → 400;
  `Db::allTracks(limit)` — тот же SELECT, что `tracksOfAlbum`, но без WHERE, `ORDER BY
  t.album_id, t.track_no LIMIT ?`). В `mbcore`: транспорт PATCH (`HttpRequest::method/body`,
  `Content-Length`+тело в `http_posix`), `ApiClient::tracks/playlists/providers/
  providerSetEnabled` (PATCH `/api/v1/providers/{id}` с `{"enabled":bool}`), C-API
  `mbcoreTracks/mbcorePlaylists/mbcoreProviders/mbcoreProviderSetEnabled` (JSON
  `{"items":[...]}` / `{"status":"updated"}`, при ошибке NULL + текст в out_err, освобождение
  через `mbFree`). Тесты: юниты mbcore (FakeHttp + PATCH-ловушка; мини-HTTP-сервер для C-API)
  и E2E-ассерт `/library/tracks` (`"title":"Alpha"`, `"items"`, `limit=1` → 1 трек).
- **Подписанный доступ к аудио (инкремент, фаза 3):** `Db::isApprovedFollower(actor)` —
  `SELECT approved FROM followers WHERE actor = ?` (true только при `approved = 1`);
  помощник `httpd::signedApprovedFollower` в federation-TU: требует заголовки
  `Signature`/`Digest`/`Date`/`Host`, проверяет свежесть `Date`, резолвит ключ по keyId
  (локальный актор → ключ из конфига, внешний → фетч actor-документа), `verifyRequest`
  (GET, пустое тело), актор из keyId (без `#...`) должен быть одобренным подписчиком.
  В `routeRequest` стрим `/api/v1/tracks/{id}/stream` принимает подписанный запрос
  одобренного подписчика до Bearer-gate (Bearer владельца — как раньше). E2E двух
  инстансов: unsigned стрим → 401, подписанный GET одобренного подписчика → 206.
- **Create/Update/Delete (Track) во входящем inbox (инкремент, фаза 3):** колонка
  `tracks.external_id` (CREATE TABLE + ALTER-миграция; `TrackRow`/`readTrack`/SELECT/`insertTrack`),
  методы `trackByExternalId(provenance, external_id)`, `updateFederatedTrack`,
  `deleteActivity`. В `handleInboxRequest`: `Create(Track)` создаёт federated-трек с
  метаданными (файл не передаётся; путь-заглушка `federated://…`), идемпотентен по
  `external_id`+provenance актора (повторный `Create` обновляет, а не дублирует);
  `Update` меняет name/альбом/год; `Delete` удаляет трек по `external_id` только если
  `provenance != "local"` («своё — никогда»), а `Delete(Listen)` удаляет активность из
  `activities`. E2E двух инстансов: A→B подписанные Create/Update/Delete — поиск на B
  находит/обновляет/теряет federated-трек.
- **Watch-папка (inotify) (инкремент, фаза 2):** модуль `mb.watch` — рекурсивный inotify
  по корням библиотеки: маска `IN_CREATE/IN_MOVED_TO/IN_CLOSE_WRITE/IN_MOVED_FROM/IN_DELETE`
  (+`IN_DELETE_SELF/IN_MOVE_SELF`), wd→path карта под мьютексом (повторное добавление
  исключено), новые подкаталоги слушаются автоматически, удалённые — снимаются и не
  добавляются до появления вновь; `IN_IGNORED` пропускается. Воркер: `poll(fd, 500)`,
  дебаунс 1 с → `Mb::scan()` (дедуп через `trackExists`); флаг `--no-watch` отключает.
  E2E: файл, добавленный в библиотеку после старта сервера, индексируется без ручного
  скана (поиск находит «Watch Track»).
- **Аудитории now_playing (инкремент, фаза 3):** таблица `settings` (key/value) и
  `GET/PATCH /api/v1/federation/settings` (`now_playing_audience` =
  `public|followers|off`, дефолт `followers`; некорректное значение → 400). В `publish`
  для `Listen`: `off` → 409 «now playing disabled», `public` → `to: [Public]`,
  `followers` → `actor/followers` (как раньше); `Like` от настройки не зависит.
  E2E: PATCH public → out-активность с `https://www.w3.org/ns/activitystreams#Public`,
  PATCH off → 409, возврат к `followers`.
- **Provenance, квоты и GC (инкремент 21, фаза 3):** у треков — `provenance`
  (`local`/`federated:<actor>`) и `size_bytes` (сканер пишет размер файла; миграция
  ALTER TABLE для старых БД); таблица `quotas` (actor → max_bytes) и API
  `GET/PATCH /api/v1/federation/quotas`. `POST /api/v1/federation/gc` группирует
  не-локальные треки по provenance: у группы с квотой > 0 при превышении удаляет самые
  старые (по id) треки (файл + строка, `playlist_items` — каскадом) до входа в квоту;
  ответ `{deleted, freed_bytes, actors}`. «Своё — никогда»: `local`-треки не трогаются
  (явная проверка provenance). `POST /api/v1/federation/tracks` — плейсхолдер семени
  federated-трека до обработки входящего Create(Track) в inbox. E2E: 300+100 байт при
  квоте 350 → GC удалил трек, локальный стрим по-прежнему 206. Осталось: полный RBAC
  с ролями (friend/trusted), политика while-referenced + grace.
- **WS-шина событий (инкремент, фаза 2):** модуль `mb.events` — потокобезопасный синглтон
  с подпиской/публикацией JSON-сообщений (`{"type","data"}`); `GET /ws` (WebSocket,
  токен через `?token=`) отдаёт live-события: `job` (create/running/done/failed,
  рестарт-пометка interrupted), `providers` (загрузка аддона, enable/disable),
  `provider.event` (`jsonEmit` аддонов через ABI) и `listen` (ActivityPub Listen).
  Сессия WS в одном потоке: подписка кладёт сообщения в очередь, цикл пишет клиенту
  и опрашивает входящие с таймаутом. E2E-проба `mb-ws-probe`
  ([scripts/e2e-plugins.sh](../scripts/e2e-plugins.sh)): import → job-событие по WS.
  Критерий фазы 2 («новый аддон в телефоне без обновления») закрыт серверной частью —
  остаётся клиентский discovery-UI (подписка iOS на `/ws`).
- **Модульность: конфиги провайдеров вынесены из ядра в аддоны (config_json в БД + configure),
  ядро знает только capability-имена:** из `Config` и CLI удалены
  `--musicbrainz-url/--coverart-url/--lrclib-url/--lastfm-*/--telegram-*`; конвейеры ядра
  (enrich/обложки/тексты/scrobble/recommend/bridge) шлют аддонам только generic-поля —
  без `endpoint`/`credentials`. Конфиг провайдера хранится в `plugins.config_json` (SQLite,
  миграция ALTER TABLE) и применяется через `configure()` при загрузке, включении и
  `PATCH /api/v1/providers/{id}/config`; `GET /api/v1/providers/{id}/config` отдаёт его.
  Аддоны musicbrainz/coverart/lrclib/lastfm/telegram читают конфиг из `configure()`
  (дефолты в коде аддона). E2E ставит конфиги через PATCH и проверяет их персистентность.
- **Фаза 1 (инкремент 1):** сервер-ядро готово — C++23-модули (`mb.core/mb.db/mb.library/mb.http`),
  скан библиотеки (TagLib: FLAC/MP3/WAV/…), SQLite-индекс, REST API (альбомы/артисты/поиск/скан),
  Range-стриминг (206 + `Content-Range`), bearer-авторизация, nix dev-shell (`infra/flake.nix`),
  тестовые фикстуры (`scripts/make-fixtures.sh`). См. [server/README.md](../server/README.md).
- **`mbcore` готов (инкремент 2):** модели (`Album/Track/Artist/AlbumDetail`), API-клиент над
  абстрактным `HttpClient` (JSON, URL-энкодинг, коды ошибок), очередь воспроизведения
  (shuffle/repeat/select/advance), модель библиотеки (избранное), POSIX-транспорт для
  Linux/Android. 11 юнит-тестов (`ctest`) и интеграционный тест против живого сервера
  (реальный HTTP + Range 206). См. [core/README.md](../core/README.md).
- **C-API и iOS-каркас (инкремент 3):** C-API `mbcore.h` (opaque-клиент, JSON-ответы, коды
  ошибок, `mb_free`) — проверен интеграционным тестом, включая ошибочный токен (rc=3);
  iOS-каркас: xcodegen-спека ([ios/project.yml](../ios/project.yml)), bridging header,
  Swift-обёртка C-API, экраны Библиотека/Альбом/Плеер (AVPlayer + Range), Linux-CI
  ([.github/workflows/ci.yml](../.github/workflows/ci.yml)), macOS-джоба под флагом.
  Сборка iOS проверяется в CI на macOS-раннере (локально Linux — нет Xcode).
- **Фаза 2 — старт (инкремент 4):** реестр аддонов `mb.plugins` — dlopen `plugins/*.so`,
  разбор манифестов, enable/disable с персистом в SQLite, `GET /providers`, `PATCH /providers/{id}`,
  `POST /providers/{id}/search` (сквозной вызов ABI). E2E: [scripts/e2e-plugins.sh](../scripts/e2e-plugins.sh)
  на mock-аддоне из SDK. Дальше: `POST /import` через аддон-источник, метаданные
  (MusicBrainz/AcoustID/CAA/LRCLIB) как аддоны, `GET /packs`.
- **Единые соглашения об именовании (инкремент 5):** PascalCase для классов и неймспейсов
  (`Mb`, `MBCore`, `PluginHost`), camelCase для функций/методов (`parseArgs`, `streamUrl`),
  snake_case для переменных, C-API — `mbcoreClient*`, ABI аддонов — `MbCtxV1`/`MbPluginV1`.
  Обновлены сервер, SDK аддонов, `mbcore`, C-API, Swift-мост и документация
  ([architecture.md §9](architecture.md)); после чистых пересборок зелёные unit-тесты,
  интеграция и E2E аддонов.
- **Импорт через аддоны (инкремент 6):** очередь задач `mb.jobs` (in-memory), `POST /import`
  (202 + job), асинхронный вызов `importSubmit` аддона, `GET /jobs/{id}` и `GET /jobs`
  с progress/log/result. E2E: mock-аддон → job `done` с карточками. Дальше: staging-каталог и
  скачивание в аддонах, персистентность задач, WS-события `providers.changed`/`job.updated`,
  метаданные-аддоны (MusicBrainz/AcoustID/CAA/LRCLIB), `GET /packs`.
- **Staging-пайплайн (инкремент 7):** `--staging` (по умолчанию `data/staging`), сервер
  подставляет `staging_dir` в params импорта, после `importSubmit` сканирует staging в
  библиотеку; job возвращает `{"imported": N}`. Пример-аддон `fixtures`
  ([README](../server/plugins/examples/fixtures/README.md)): копирует файлы в staging — E2E
  проверяет, что после импорта альбом получает новый трек.
- **Метаданные из интернета (инкремент 8):** HTTP/HTTPS-клиент `mb.net` (Beast+OpenSSL,
  таймауты, редиректы), MusicBrainz-клиент `mb.enrich` (парсинг recording-search → кандидаты
  {mbid,title,artist,album,year,score}), `POST /tracks/{id}/enrich` → job с кандидатами.
  Проверено юнит-тестом парсинга и E2E через локальный stub MusicBrainz (`--musicbrainz-url`).
  Далее: применение метаданных (`PATCH /tracks/{id}/metadata`), аддоны-провайдеры метаданных
  поверх ABI (`httpGet`), обложки (CAA) и тексты (LRCLIB), `GET /packs`.
- **ABI доведён до целевого + PATCH метаданных (инкремент 9):** ABI расширен до
  [addons.md §4](addons.md): `httpGet` в контексте (сеть ядра для аддонов),
  `metadataSearch(..., err)`, `metadataFetch`, `importSubmit(..., staging_dir, ...)`,
  `scrobble`/`recommend` (поля для фазы 4); `mb_plugin_abi = 3` (ревизия на месте — внешних
  потребителей SDK ещё нет). Реализован `PATCH /tracks/{id}/metadata` (название трека,
  год/жанр альбома). E2E: fixtures-аддон качает JSON через `httpGet`; PATCH меняет трек,
  поиск находит новое название, год альбома обновлён.
- **Обложки из интернета (инкремент 10):** enrich job после MusicBrainz-поиска берёт
  `release_mbid` первого кандидата, качает `front-500` из Cover Art Archive
  (`--coverart-url`), сохраняет в `data/art/{album_id}.jpg`, пишет `cover_path` в SQLite и
  отдаёт `cover_url` (`/api/v1/artwork/{album_id}`); миграция схемы (ALTER TABLE) для старых БД.
  E2E: stub CAA → обложка скачана, `/artwork/1` отдаёт 200, `cover_url` в альбоме.
  Далее: тексты LRCLIB, `GET /packs`, персистентность job, WS-события.
- **Тексты и клиентские паки (инкремент 11):** `mb.lyrics` — клиент LRCLIB
  (`--lrclib-url`), `GET /tracks/{id}/lyrics` → `{plain, synced (LRC), source}`;
  `GET /packs` — манифесты паков из `--packs` (для iOS: шейдер-паки/темы).
  Юнит-тест разбора LRCLIB + E2E через stub (синхронные строки и список паков).
  Далее: персистентность job, WS-события, last.fm-аддон, федерация (фаза 3).
- **URL-импорт — аддон (инкремент 20):** `org.musicbox.urlimport` (`import.source`):
  скачивает прямые ссылки (`params.urls`/`params.url`) через ABI `httpGet` в staging,
  ядро индексирует; ответ `{downloaded, files, failed}`. Покрывает прямые файлы Bandcamp
  и ссылки на файлы из Telegram (скрейпер Bandcamp-страниц и MTProto-клиент — отдельные
  задачи). E2E: скачивание по URL → sha256 совпадает с исходником → `imported:1`.
  Далее: bridge-аддоны (уведомления), шейдеры/DSL, Funkwhale-интероп, iOS-CI.
- **last.fm — аддон (инкремент 19):** `POST /tracks/{id}/scrobble` (правило ≥50% трека;
  событие и креды передаются аддонам `scrobble`), `GET /api/v1/recommendations?track_id=`
  (карточки `{source,track,artist,reason,actions}` от аддонов `recommend`). Аддон
  `org.musicbox.lastfm`: `track.scrobble` с подписью `api_sig` (MD5, OpenSSL) и
  `track.getSimilar`; креды из конфига (`--lastfm-api-key/--lastfm-api-secret/--lastfm-session`).
  E2E: stub last.fm (`scripts/mb-stub.py`) — скроббл `scrobbled:true`, рекомендации `source:lastfm`.
  Далее: import.source-аддоны (URL → Bandcamp/Telegram-ссылки), bridge-аддоны, шейдеры/DSL.
- **Метаданные — в аддоны (инкремент 18):** нативные `mb.enrich`/`mb.lyrics` удалены.
  Конвейер ядра теперь generic: `metadata.lookup` (кандидаты) → `metadata.artwork`
  (URL обложки; байты качает ядро) → `metadata.lyrics` (тексты). Реализованы аддоны
  `org.musicbox.musicbrainz`, `org.musicbox.coverart` (CAA), `org.musicbox.lrclib`
  поверх ABI (`httpGet`, `metadataSearch`, `metadataFetch`). E2E: enrich через аддоны
  (кандидаты MB + обложка CAA), тексты через LRCLIB; двух-инстансовая федерация.
  Далее: Bandcamp/Telegram (import.source), last.fm (scrobble/recommend), bridge-аддоны.
- **Фаза 3, allowlist/очередь/троттлинг (инкремент 17):** персистентная очередь доставки
  (таблица `deliveries`, воркер в отдельном потоке, экспоненциальный бэкофф 5→405 с, до 5
  попыток), allowlist-API (`GET/PATCH /api/v1/federation/followers`), блок-лист доменов
  (`GET/POST /api/v1/federation/blocked`), проверка домена в inbox и при доставке,
  троттлинг `Listen` (1 раз в 5 минут на трек → 429), `GET /api/v1/federation/queue`
  для диагностики. E2E: pending-follower → approve → publish Listen → запись в очереди,
  повторный Listen → 429, blocked-домен в списке. Далее: доставка в реальный peer
  (Funkwhale/Mastodon), Listen-«сейчас играет» в UI, фаза 4 (last.fm).
- **Фаза 3, доставка и outbox (инкремент 16):** POST-клиент в `mb.net`; `deliverActivity`
  (подпись + доставка, 3 ретрая), `Accept`-доставка на `Follow`, окно `Date` ±60 с,
  привязка подписи к актору активности (403 при несовпадении); inbox хранит направление
  активностей, `Undo` удаляет подписчика; `GET /federation/actors/{name}/outbox`
  (OrderedCollection); `POST /api/v1/federation/publish` (Bearer) — `Listen`/`Like`
  с доставкой одобренным подписчикам. E2E: signed Follow → Accept, publish Listen → outbox,
  signed Undo → подписчик удалён; юнит-тест свежести `Date`. Далее: одобрение подписчиков
  (allowlist API), `Accept/Undo` извне, Listen-троттлинг, блок-лист.
- **Фаза 3, HTTP Signatures и inbox (инкремент 15):** RSA-2048 идентичность актора
  (`data/federation/key.pem|pub.pem`, генерируется при `--instance`), `publicKeyPem` в actor
  документе; подпись/проверка draft-cavage (`(request-target) host date digest`, rsa-sha256,
  Digest = SHA-256), `Signature`/`Date`/`Digest` заголовки; inbox (`POST /federation/inbox`,
  `POST /federation/actors/{name}/inbox`): без подписи — 401, внешний актор фетчится для ключа,
  активности идемпотентно в SQLite, `Follow` → подписчик (одобрение вручную — allowlist);
  `GET /federation/actors/{name}/followers`. Юнит-тест round-trip/тамперинга + E2E
  (unsigned 401 → signed Follow 202 → followers). Далее: outbox/доставка, Accept/Undo,
  Listen/Like, Date-окно ±60с и блок-лист.
- **Фаза 3, фундамент федерации (инкремент 14):** модуль `mb.federation` — WebFinger
  (`acct:actor@instance` → актор), ActivityPub Actor (`Person` с `inbox/outbox/followers/
  following/sharedInbox`), NodeInfo 2.1 (discovery + документ со статистикой). Публичные
  маршруты работают без Bearer, включаются `--instance HOST` (+`--actor`, `--public-url`).
  URL-схема — как в [federation.md](federation.md): `/federation/actors/{name}`, `/federation/inbox`.
  E2E: webfinger/actor/nodeinfo, неизвестный актор → 404. Далее: RSA-ключи и HTTP Signatures,
  inbox/outbox с активностями (Follow/Accept/Listen/Like), allowlist и доставка.
- **Загрузка треков и ETag (инкремент 13):** `POST /api/v1/upload` (multipart, до 512 МБ):
  файлы сохраняются в staging уникальными именами, затем скан индексирует их; задача
  персистентна и возвращает `{saved, saved_bytes, imported}`. Стрим получил `ETag`
  (размер+mtime) и поддержку `If-Range` (чужой ETag → 200 полный файл). E2E: upload
  → job done → sha256 стейджнутого файла совпадает с исходным; проверка ETag/If-Range.
  iOS: `preferredForwardBufferDuration = 15` + `automaticallyWaitsToMinimizeStalling`,
  обложки альбомов через `AsyncImage` (относительный `/api/v1/artwork/{id}` резолвится от baseURL).
  Далее: фаза 3 — федерация.
- **Fix: обрыв стрима на 64 КБ:** Beast-сериализатор `buffer_body` требует обработки
  `http::error::need_buffer` при повторных `http::write`; без этого исключение уходило в
  error-ответ посреди потока (файл 69844 байт отдавался как 66034: 64 КБ + JSON ошибки).
  Исправлено (ec-вариант `write` с очисткой need_buffer); в E2E добавлена sha256-проверка
  полного стрима и большого Range (бит-в-бит с файлом).
- **Персистентность задач (инкремент 12):** `JobStore` пишет задачи в SQLite
  (таблица `jobs`, write-through), при старте загружает историю; незавершённые задачи
  помечаются `failed: interrupted by restart`. E2E: после рестарта сервера `job-1`
  возвращается со статусом `done` и результатом. Фаза 2 закрыта (WS-события — по мере
  надобности клиента); далее фаза 3 — федерация (ActivityPub по [federation.md](federation.md)).

## Зависимости

Фаза 2 зависит от 1 (конвейер импорта); 3 — от 1–2 (модель users, шина событий, GC поверх
происхождения треков); 4 — от 2 (SDK) и 1 (события воспроизведения); 5 — от 1 (движок);
6 — от всего; 7 — только от 3 (границы `mb.fed`). Параллелить можно: 2 и 3 частично
(реестр аддонов не зависит от федерации), 4 и 5 независимы друг от друга.
