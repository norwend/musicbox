# Аудит корректности ядра: сервер + mbcore

Дата: 2026-12-05. Исполнитель: core-auditor (задача t3).

Область: `server/`, `core/`, `docs/api/openapi.yaml`, `docs/architecture.md` §5,
`docs/federation.md`. Исходники не менялись; временные артефакты — только в `build/`.

## 0. Что проверено (воспроизводимо)

1. Сборка и юнит-тесты — **OK**:

   ```bash
   XDG_CACHE_HOME=$PWD/build/nix-cache nix develop path:$PWD/infra#server -c bash -c \
     'cmake -S server -B build/server -G Ninja && cmake --build build/server && \
      cmake -S core -B build/core -G Ninja && cmake --build build/core && \
      ctest --test-dir build/server --output-on-failure && \
      ctest --test-dir build/core --output-on-failure'
   ```

   Результат: server 3/3, core 3/3 — все пройдены.

2. E2E — **OK**: `scripts/e2e-plugins.sh` завершился `PLUGINS E2E OK`
   (провайдеры, watch, WS, конфиги, федерация self/два инстанса, подписи, квоты/GC,
   last.fm, bridge, stream-integrity sha256 + Range, cue-разделение, playlists,
   favorites/plays, профиль, транскод alac/aac128, packs, enrich, lyrics, upload/urlimport).

---

## Находки (по severity)

### HIGH

#### H1. Инъекция shell-команд через имя файла / метаданные cue
- Файлы/строки: `server/src/mb.library.cppm:79-87` (`shellQuote`), `:242-251` (cue split через
  `std::system`); `server/src/mb.http_core_impl.cpp:48-50` (`popen`, транскод);
  `server/src/mb.http_media_impl.cpp:124-129` (`previewCommand`), `:195` (`std::system`).
- Проблема: `shellQuote` оборачивает строку в двойные кавычки и экранирует только `"` и `\`,
  но внутри двойных кавычек shell по-прежнему раскрывает `$VAR`, `$(...)` и `` `...` ``.
  В `ffmpeg -i <path>` / `-metadata title=<title>` подставляются пути файлов и поля тегов
  (`title`/`artist`/`album`) из тегов TagLib и текста `.cue`. Файл с именем вида
  `x$(touch /tmp/pwned).flac` или cue с `TITLE "$(cmd)"` даёт произвольное выполнение команд
  от пользователя сервера при сканировании/стриминге/превью.
- ТЗ исправления: не собирать команду через shell из недоверенных строк. Перейти на
  `fork()+execv()` с массивом аргументов (или использовать `posix_spawn`); для `ffmpeg`
  всегда передавать путь и метаданные как отдельные argv-элементы. Если shell необходим —
  экранировать по правилам POSIX single-quote (`'` → `'\''`). Добавить регрессионный тест с
  именем файла, содержащим `$(...)`/пробел/кавычку.

#### H2. Необработанные исключения в фоновых потоках роняют весь сервер
- Файлы/строки: `server/src/mb.http_media_impl.cpp:871-894` (upload-thread), `:921-941`
  (import-thread); аналогично `server/src/mb.delivery_impl.cpp:19-33` (delivery-воркер).
- Проблема: тело `std::thread(...).detach()` в upload/import не обёрнуто в try/catch.
  `Mb::scan`/`jobs.*`/`db.*` кидают исключения (ошибка SQLite, файловая система), а
  исключение, вылетевшее из функции потока, вызывает `std::terminate()` → падение всего
  процесса. Контраст: enrich-воркеры (`runLibraryEnrichJob`, `tracks/{id}/enrich`) обёрнуты
  корректно.
- ТЗ исправления: весь код каждого detached-потока заворачивать в `try { ... } catch (...)`
  с `jobs.fail(id, msg)` (или лог) и никогда не давать исключению покинуть поток. То же —
  для delivery-воркера (там хотя бы `finishDelivery/failDelivery`).

#### H3. SSRF при резолве внешнего ключа актора (федерация)
- Файлы/строки: `server/src/mb.http_federation_impl.cpp:99-118`, `:313-330` (фетч
  `keyId`/actor), `:613-630` (follow); клиент без лимитов — `server/src/mb.net_impl.cpp:111-152`
  (`httpGet`/`httpPost`).
- Проблема: сервер фетчит URL, заданный атакующим в `Signature keyId` (или `actor` при follow),
  без фильтра приватных/loopback/link-local/metadata-адресов, без ограничения размера тела
  ответа и с синхронным `getaddrinfo` без таймаута (признано в TODO). Публичный inbox →
  SSRF во внутренние сети/облачные метаданные и потенциальное исчерпание памяти ответом без
  Content-Length-лимита.
- ТЗ исправления: guard URL (запрет loopback/private/link-local/169.254.169.254 и т.п.),
  лимит тела ответа (напр. 1 МБ) и таймаут DNS; кэшировать ключи акторов с TTL; закрыть
  follow тем же guard.

#### H4. mbcore `ApiClient::playlists()` несовместим с сервером
- Файлы/строки: `core/src/api.cpp:208-219` (ждёт `{"items":[...]}`); сервер отдаёт голый
  массив — `server/src/mb.http_media_impl.cpp:374-386` (соответствует `docs/api/openapi.yaml:364-374`);
  тест маскирует баг неверной фикстурой — `core/tests/test_mvp.cpp:159-178`.
- Проблема: `GET /api/v1/playlists` возвращает JSON-массив, а клиент вызывает
  `json.at("items")` → всегда ошибка «bad json». Юнит-тест подменяет ответ объектом с
  `items`, поэтому проходит.
- ТЗ исправления: в клиенте итерировать массив напрямую (`for (item : j)`); поправить
  фикстуру теста на голый массив, как у реального сервера.

---

### MEDIUM

#### M1. API отстаёт от целевого контракта `docs/api/openapi.yaml`
- Файлы/строки и конкретика:
  - `/library/albums` игнорирует `year`, `genre`, `cursor`, `limit` и не отдаёт `next_cursor` —
    `server/src/mb.http_core_impl.cpp:490-496`.
  - `/library/artists` игнорирует `sort`/`cursor`/`limit`; маршрут `/library/artists/{id}`
    (с `albums`/`appears_on`) отсутствует — `:513-518`.
  - `/library/tracks` игнорирует `filter` (`recent|favorites|needs_enrich|missing`) и `cursor` —
    `:520-534`.
  - `/search` отдаёт `{items:[Track]}`, а не `{albums,artists,tracks}`; поиск LIKE по всей
    таблице, не FTS5 — `:602-611`, `server/src/mb.db.cppm:341-351`.
  - `/library/scan` — синхронный 200 со статистикой вместо 202+Job (`:592-599`); маршрут
    `/library/organize` не реализован.
  - `/artwork/{id}` игнорирует `size` (128/256/512/1200) — `:659-676`.
  - `/tracks/{id}/metadata` молча игнорирует `artists`/`album`/`mbids`/`artwork_url` —
    `:627-657`.
  - JSON `Album`/`Track` не содержит поля из схемы (`mbid`, `favorite`, `needs_enrich`,
    `import_warnings`, `provenance`, `remote_origin`) — `server/src/mb.http_shared_impl.cpp:179-194`.
- ТЗ исправления: привести маршруты/схемы к openapi либо явно задокументировать дельту как
  «не реализовано» в `server/README.md`/`docs/roadmap.md` и пометить `x-phase`. Как минимум —
  вернуть код 202 для scan, поддержать `filter`/курсорную пагинацию на списочных эндпоинтах
  и поля схемы.

#### M2. Транскод-стрим игнорирует Range/If-Range/ETag и не кэшируется
- Файлы/строки: `server/src/mb.http_core_impl.cpp:30-89`.
- Проблема: `fmt=alac/aac256/aac128` всегда 200 с chunked, без `Accept-Ranges`/`Content-Length`/
  `ETag`/206; каждый запрос заново запускает ffmpeg (кэш `data/cache/` LRU из
  `architecture.md` §5/§7 не реализован); нет лимита конкурентности и таймаута ffmpeg.
- ТЗ исправления: кэшировать транскоды атомарно (tmp+rename) с LRU и лимитом конкурентности;
  для исходного — уже корректно. Для транскода минимум задокументировать отсутствие Range;
  в идеале поддержать 206 по предзаписанному кэшу.

#### M3. HTTP: поток на соединение без таймаута чтения
- Файлы/строки: `server/src/mb.http_impl.cpp:150-204` (синхронный `http::read` без дедлайна,
  `std::thread(...).detach()` на соединение), `:155` (`body_limit` 512 МБ целиком в память).
- Проблема: медленный/молчащий клиент держит поток неограниченно (DoS), тело буферизуется
  целиком. Противоречит `architecture.md` §7 («один io_context на поток, корутины»).
- ТЗ исправления: `tcp_stream::expires_after` на чтение/запись; ограничить потоковую модель
  или перейти на async; рассмотреть стриминг multipart вместо полной буферизации.

#### M4. Битый манифест аддона роняет сервер при старте
- Файлы/строки: `server/src/mb.plugins_impl.cpp:116-120`.
- Проблема: после try/catch вокруг `json::parse` итерация `manifest["capabilities"]` и
  `cap.get<std::string>()` идут вне try/catch. Если `capabilities` не массив или содержит не
  строку — `nlohmann::json` бросает, исключение уходит в `main` → фатальный выход.
- ТЗ исправления: валидировать `capabilities` (is_array + is_string) в try/catch и пропускать
  дефектный аддон с логом.

#### M5. Один глобальный мьютекс плагинов + блокирующие сетевые вызовы
- Файлы/строки: `server/src/mb.plugins_impl.cpp:307-327`, `:329-394`; `server/src/mb.http_federation_impl.cpp:593`
  (`notifyAll` в потоке запроса publish).
- Проблема: `metadataSearch/metadataFetch/recommend/scrobble/notifyAll/importSubmit/setEnabled`
  держат `impl_->mu` во время вызова плагина, который может делать сеть (last.fm, bridge).
  Медленный scrobble блокирует все остальные операции плагинов и смену конфигов.
- ТЗ исправления: отделить блокировку состояния от исполнения операций; сетевые/долгие
  вызовы плагинов выносить из-под мьютекса (snapshot + exec) или выполнять на отдельном пуле.

---

### LOW

#### L1. `claimDelivery` не атомарен, формула backoff не совпадает с комментарием/доком
- Файлы/строки: `server/src/mb.db.cppm:999-1029`; `docs/federation.md:127,130`.
- Проблема: `claimDelivery` делает SELECT без пометки/занятия строки (сейчас один воркер —
  ок, но при росте воркеров будет дублирование); `next_at = now + 5*(1<<attempts)` даёт
  5/10/20/40/80 с, а комментарий обещает 5/15/45/135/405 с (и в доке «3 ретрая» vs «5 попыток»).
- ТЗ исправления: сделать атомарный claim (`UPDATE ... RETURNING` в одной транзакции);
  исправить формулу на `5 * 3^attempts` или поправить комментарий/док.

#### L2. `parseRange` не проверяет единицу и крайний случай пустого файла
- Файлы/строки: `server/src/mb.http_shared_impl.cpp:207-232`; `server/src/mb.http_core_impl.cpp:109`.
- Проблема: принимает `items=0-5` как `bytes`; при `total==0` суффиксный диапазон даёт
  `end = total-1` (андерфлоу `uint64_t`). Для индексированных треков total>0, поэтому
  практический эффект минимален.
- ТЗ исправления: требовать токен `bytes=`; обрабатывать `total==0` (416 или пустой 206).

#### L3. Ответ 416 отдаётся как `application/json`, не `application/problem+json`
- Файлы/строки: `server/src/mb.http_core_impl.cpp:118-128`.
- ТЗ исправления: использовать RFC 7807 content-type и добавить `Accept-Ranges: bytes`.

#### L4. Схема SQLite расходится с `architecture.md` §5
- Файлы/строки: `server/src/mb.db.cppm:71-181`; `docs/architecture.md:96-98`.
- Проблема: фактические таблицы — `albums` (а не `releases`), нет `artist_credits`,
  `track_artists`, `artwork`, `tokens`, `users`, `principals`, отдельной `plugin_config`
  (колонка `plugins.config_json`), федеративные таблицы названы `activities/deliveries/
  followers/blocked_domains` вместо `federation_*`. Часть (users/tokens/principals) явно
  отложена (`docs/federation.md` §8), но остальное — структурный дрейф «источника истины».
- ТЗ исправления: синхронизировать `architecture.md` §5 с фактической схемой фазы 1 и явно
  перечислить отложенные таблицы.

#### L5. `addPlaylistTracks` игнорирует `position`; GC оставляет сирот в `favorites`
- Файлы/строки: `server/src/mb.db.cppm:888-902`; `server/src/mb.http_federation_impl.cpp:808-857`.
- Проблема: параметр `position` из `POST /playlists/{id}/items` не используется (всегда
  append); при удалении federated-трека GC нет FK на `favorites`, остаётся строка-сирота
  (безвредно, но копится).
- ТЗ исправления: поддержать `position`; чистить/фильтровать `favorites` при GC.

#### L6. Bearer-сравнение в `authorized()` не constant-time
- Файлы/строки: `server/src/mb.http_shared_impl.cpp:141-146` (query-токен уже
  constant-time в `mediaQueryTokenAuthorized`).
- ТЗ исправления: использовать `CRYPTO_memcmp` и для Bearer-ветки.

---

## Итог

- Блокеров нет: сборка, ctest и E2E проходят, основная функциональность работает.
- 4 высоких (командная инъекция, падение из фоновых потоков, SSRF, сломанный mbcore-метод),
  5 средних, 6 низких. Детали и ТЗ — выше.
