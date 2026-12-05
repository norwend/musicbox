# Сводный отчёт ревизии MusicBox

- **Дата:** 2026-12-05
- **Исполнитель:** `triage-lead` (задача `t5`)
- **Источники:** `docs/audit/docs-gap.md` (t1), `docs/audit/modularity.md` (t2),
  `docs/audit/core-correctness.md` (t3), `docs/audit/ui.md` (t4).
- **Изменено:** только `docs/audit/report.md` (этот файл) и `docs/roadmap.md`.
  Исходный код (`server/`, `core/`, `ios/`, `scripts/`) не изменялся — ниже только ТЗ на фиксы.

---

## 1. Итоговое заключение (адекватность/правильность относительно docs/)

Проект **работоспособен, но не синхронизирован с документацией**. Сборка, `ctest`
(server 3/3, core 3/3) и E2E (`scripts/e2e-plugins.sh` → `PLUGINS E2E OK`) проходят
(t3 §0); основная функциональность — сканирование библиотеки, cue-разделение, SQLite-индекс,
REST, Range/ETag-стриминг original, транскод ALAC/AAC, аддон-движок, generic-конвейер
метаданных, staging-импорт, watch-папка, WS-шина, федерация (приём + подписанный стрим),
last.fm/bridge-аддоны, mbcore/C-API/офлайн-менеджер и iOS-каркас с Now Playing — реализована
и в целом согласована с кодом (t1 §7 «опорные точки»).

Три класса проблем, отсортированные по влиянию:

1. **Контракт/безопасность (код, чинить в первую очередь).**
   - Блокер контракта: `GET /api/v1/playlists` отдаёт голый JSON-массив, а
     `mbcore::ApiClient::playlists()` ждёт `{"items":[...]}` — iOS-экран плейлистов не работает
     с реальным сервером (t1 §6.4, t3 H4).
   - Высокие: shell-инъекция через `shellQuote`+`std::system` (t3 H1), падение сервера из
     detached-потоков без try/catch (t3 H2), SSRF при фетче keyId/actor в федерации (t3 H3).

2. **Модульность (нарушение заявленных границ).**
   - MusicBrainz-специфика утекла в ядро метаданных (t2 P1); `mb.federation` зависит от
     `mb.core`/`mb.net` вопреки ADR-0006 (t2 P2); ABI не проверяется при `dlopen` и версия
     рассинхронизирована 2↔3 (t2 P3); `getParam` — заглушка (t2 P4); нет модуля `mb.media`,
     ffmpeg-оркестрация продублирована (t2 P5/P6/P10).
   - При этом реестр аддонов и конфиги провайдеров — чисто generic (t2 P11).

3. **Документация вводит в заблуждение.**
   - `docs/roadmap.md` содержал взаимоисключающие статусы (CUESHEET, WS, bridge.xmpp, Bandcamp,
     Now Playing, офлайн-менеджер, iOS-CI, ABI v2/v3, цель iOS 18 vs 26) — исправлено в этой
     задаче (см. §6).
   - `docs/api/openapi.yaml` сильно отстал от реального API (t1 §6), `docs/architecture.md`
     §3/§5 описывают несуществующие события `mb.events` и таблицы БД (t1 §5.11–5.12, t3 L4).

**Вердикт:** основную функциональность можно и нужно доводить до «идеала» (ТЗ в §4–§5);
feature-freeze ставится только на «экстра» (фазы 5–7 и опциональные дополнения) — см. §2.

---

## 2. Решение feature-freeze (уточнённая рамка пользователя)

**Заморожено (вне основной функциональности, «дорогие/внешние экстра»):**

| Область | Фаза/статус | Обоснование |
|---|---|---|
| Шейдеры / CustomEngine / FFT / EQ | фаза 5 | визуально-аудио «экстра», не мешает слушать музыку |
| Хабы / DSL / Android | фаза 6 | отдельный проект/клиент, не основная функциональность |
| Funkwhale-интероп + выделение `mb.fed` | фаза 7 | внешний интероп, выключатель в настройках |
| HLS-лесенка | опционально | дорогое дополнение к стримингу |
| Мастодон / ListenBrainz / `bridge.matrix` / многопользовательность | опционально | внешние экстра |

**НЕ заморожено — основная функциональность (чиним и полируем):**

- Прослушивание: экран плеера, мини-плеер, Now Playing (локскрин/фон), очередь,
  управление воспроизведением, прогресс/перемотка, обложка, scrobble, обработка
  прерываний аудио-сессии.
- Стриминг: серверный `stream` с Range/ETag, транскод ALAC/AAC, превью, кэши производных.
- Библиотека/метаданные, аддоны/паки, федерация, API/mbcore — весь ядро-контур из §4.

Разметка внесена в `docs/roadmap.md` (таблица фаз, «Статус реализации», журнал инкрементов).

---

## 3. «Реализовано ↔ желаемое» по приоритетам пользователя

Обозначения: ✅ реализовано, ⚠️ частично/расхождение, ❌ не реализовано (по плану),
«—» не применимо. Детальная разбивка по подсистемам — `docs/audit/docs-gap.md` §2.

| Приоритет (v3 фидбек) | Желаемое по докам | Факт | Статус |
|---|---|---|---|
| ① Стриминг + cue | скан всех форматов, cue внешний/встроенный, Range/ETag, транскод ALAC/AAC, mbcore-очередь/офлайн, iOS AVPlayer+Now Playing | скан по расширению (не по содержимому), cue внешний+встроенный ✅, транскод без Range/кэша, Now Playing без артворка/scrobble | ⚠️ |
| ② Метаданные + загрузка + аддоны | ABI SDK, реестр, контент-контракты, паки, MB/CAA/LRCLIB, Bandcamp, Telegram-импорт, upload/watch, ручное сопоставление, плейлисты | SDK+реестр+конфиги ✅; MB/CAA/LRCLIB/lastfm/urlimport/bandcamp/telegrambot/xmpp ✅; MTProto и AcoustID ❌; контракт «кандидата» отсутствует (P1); `formSchema`/изоляция аддонов ❌ | ⚠️ |
| ③ Федерация | WebFinger/Actor/NodeInfo/HTTP Signatures, Follow/Accept/Undo, Listen/Like, Create/Update/Delete, RBAC+квоты+GC, подписанный доступ, fed-клиент, «Друзья» | приём ✅; отправка `Create/Update/Delete` ❌; RBAC ❌ (по плану); fed-клиент/«Друзья» ❌ (по плану) | ⚠️ |
| ④ last.fm + bridge | scrobble+recommend, экран «Для тебя», `bridge.telegram`/`bridge.xmpp` | scrobble/recommend ✅; `bridge.telegram`+`bridge.xmpp` ✅; экран «Для тебя» ❌ | ⚠️ |
| ⑤ Шейдеры | CustomEngine, шейдер-паки, прототип фонов | нет | ❌ (feature-freeze) |
| ⑥ DSL/Android/хабы | DSL-кодоген, Android на mbcore, хабы | нет | ❌ (feature-freeze) |
| Фаза 7 | Funkwhale-интероп, выделение `mb.fed` | нет | ❌ (feature-freeze) |

Ключевые контрактные расхождения «доки утверждают, кода нет» и «код сверх доков» — t1 §3/§4;
полная сверка маршрутов openapi ↔ роуты — t1 §6.

---

## 4. Приоритизированные ТЗ фиксов — §core (`server/`, `core/`, `scripts/`)

Формат: `ID. Название` → приоритет/severity, файловый scope, что поправить, критерии приёмки.

### Блок A. Блокеры контракта и безопасность (P0)

#### C1. Playlists: mbcore ждёт `{"items"}`, сервер отдаёт массив
- Severity: **B0 (блокер контракта)**. Источник: t1 §6.4, t3 H4.
- Scope: `core/src/api.cpp:208-219`, `core/tests/test_mvp.cpp:159-178`.
- Что поправить: в `ApiClient::playlists()` итерировать JSON-массив напрямую
  (`for (auto& item : j)`), а не `j.at("items")`; фикстуру юнит-теста заменить на голый массив
  (как реально отдаёт `server/src/mb.http_media_impl.cpp:374-386`).
- Критерии приёмки: `GET /api/v1/playlists` живого сервера отдаёт список без «bad json»;
  C-API `mbcorePlaylists` и Swift `CoreClient.playlists()` получают плейлисты; юнит-тест
  воспроизводит баг на старом коде и проходит на новом.

#### C2. Shell-инъекция через `shellQuote` + `std::system`/`popen`
- Severity: **HIGH** (H1).
- Scope: `server/src/mb.library.cppm:79-87,242-251`, `server/src/mb.http_core_impl.cpp:48-50`,
  `server/src/mb.http_media_impl.cpp:124-129,195`.
- Что поправить: не собирать команду shell из недоверенных строк (пути файлов, поля тегов
  `title/artist/album`, текст `.cue`). Перейти на `fork()+execv()`/`posix_spawn` с argv-массивом;
  путь и `-metadata` передавать отдельными аргументами. Если shell нужен — POSIX single-quote
  экранирование (`'` → `'\''`).
- Критерии приёмки: файл с именем `x$(touch /tmp/pwned).flac` и cue с `TITLE "$(cmd)"` не
  выполняют команду (регрессионный тест); `/tmp/pwned` не создаётся; стрим/скан/превью
  по-прежнему работают (E2E зелёный).

#### C3. Исключения из detached-потоков роняют сервер
- Severity: **HIGH** (H2).
- Scope: `server/src/mb.http_media_impl.cpp:871-894` (upload), `:921-941` (import),
  `server/src/mb.delivery_impl.cpp:19-33` (delivery-воркер).
- Что поправить: весь код каждого detached-потока обернуть в `try { ... } catch (...)`;
  при ошибке — `jobs.fail(id, msg)` (или лог), исключению запрещено покидать поток. Для
  delivery — `finishDelivery/failDelivery`.
- Критерии приёмки: сломанный путь/ошибка SQLite в фоне не вызывает `std::terminate`; сервер
  остаётся живым, задача переходит в `failed`.

#### C4. SSRF при фетче внешнего `keyId`/`actor`
- Severity: **HIGH** (H3).
- Scope: `server/src/mb.http_federation_impl.cpp:99-118,313-330,613-630`,
  `server/src/mb.net_impl.cpp:111-152`.
- Что поправить: guard URL (запрет loopback/private/link-local/`169.254.169.254`/metadata),
  лимит тела ответа (напр. 1 МБ), таймаут DNS; кэш ключей акторов с TTL; тот же guard — для follow.
- Критерии приёмки: `Signature keyId=http://127.0.0.1/...` и `169.254.169.254` отклоняются
  (403/400) без сетевого запроса внутрь; публичный inbox не фетчит приватные адреса.

### Блок B. Надёжность, отказоустойчивость, производительность (P1)

#### C5. Транскод-стрим без Range/ETag/кэша/лимитов
- Severity: **MEDIUM** (M2).
- Scope: `server/src/mb.http_core_impl.cpp:30-89`.
- Что поправить: атомарный кэш транскодов (tmp+rename) с LRU и лимитом конкурентности ffmpeg;
  минимум — задокументировать отсутствие Range. В идеале — 206 по предзаписанному кэшу.
- Критерии приёмки: повторный запрос того же `fmt` не запускает ffmpeg; кэш вытесняется по LRU;
  конкурентные транскоды ограничены; оригинал по-прежнему 206/ETag.

#### C6. HTTP: поток на соединение без таймаута; тело целиком в память
- Severity: **MEDIUM** (M3).
- Scope: `server/src/mb.http_impl.cpp:150-204` (`:155` body_limit 512 МБ).
- Что поправить: `tcp_stream::expires_after` на чтение/запись; рассмотреть стриминг multipart
  вместо полной буферизации.
- Критерии приёмки: молчащий клиент не держит поток бесконечно (закрытие по таймауту);
  загрузка не буферизует 512 МБ целиком.

#### C7. Битый манифест аддона роняет старт
- Severity: **MEDIUM** (M4).
- Scope: `server/src/mb.plugins_impl.cpp:116-120`.
- Что поправить: валидировать `manifest["capabilities"]` (`is_array` + каждый `is_string`) в
  try/catch; дефектный аддон пропускать с логом.
- Критерии приёмки: `.so` с `capabilities: 42` или не-массивом не роняет сервер (старт с warning).

#### C8. Глобальный мьютекс плагинов удерживается на сетевых вызовах
- Severity: **MEDIUM** (M5).
- Scope: `server/src/mb.plugins_impl.cpp:307-394`, `server/src/mb.http_federation_impl.cpp:593`.
- Что поправить: отделить блокировку состояния от исполнения (snapshot + exec); сетевые/долгие
  вызовы плагинов (`metadataSearch/metadataFetch/recommend/scrobble/notifyAll/importSubmit`)
  выносить из-под `impl_->mu` или выполнять на отдельном пуле.
- Критерии приёмки: медленный scrobble не блокирует смену конфигов/другие операции плагинов.

#### C9. API отстаёт от `openapi.yaml`
- Severity: **MEDIUM** (M1), + t1 §6.
- Scope: `server/src/mb.http_core_impl.cpp:490-534,592-611,627-676`,
  `server/src/mb.http_shared_impl.cpp:179-194`.
- Что поправить: `/library/scan` → 202+Job (сейчас 200); `filter`/курсорную пагинацию на
  списочных эндпоинтах; поля схемы (`mbid`, `favorite`, `needs_enrich`, `import_warnings`,
  `provenance`, `remote_origin`); `/artwork/{id}?size=`; полные поля `PATCH /tracks/{id}/metadata`.
  Либо явно задокументировать дельту как «не реализовано» и пометить `x-phase`.
- Критерии приёмки: списочные эндпоинты отвечают пагинацией/filter; scan отдаёт 202+Job;
  JSON соответствует схеме или дельта явно задокументирована.

### Блок C. Модульность ядра (аддоны/метаданные/федерация) — P2

#### C10. MusicBrainz-специфика в ядре метаданных (утечка аддона)
- Severity: **P1** (модульность).
- Scope: `server/src/mb.http_core_impl.cpp:202-245,298-374`,
  `server/plugins/examples/musicbrainz/src/musicbrainz_addon.cpp` (+ `coverart_addon.cpp`),
  `docs/addons.md` §6, `server/plugins/sdk/`.
- Что поправить: завести контракт `MetadataCandidate` (title, artist, album, year, genre,
  непрозрачный `external_id` вместо `release_mbid`) и `CoverFetch`/`LyricsFetch`; маппинг
  MusicBrainz (`artist-credit[].name`, `releases[0].id`, `date`) перенести внутрь аддона; ядро
  читает только документированные поля.
- Критерии приёмки: ядро не содержит строк `release_mbid`/`artist-credit`/`candidates`;
  `musicbrainz`+`coverart` возвращают нормализованный контракт; E2E enrich/обложки зелёный.

#### C11. Граница `mb.federation`: зависимость от `mb.core`/`mb.net`
- Severity: **P2** (модульность).
- Scope: `server/src/mb.federation_impl.cpp:14-15,144,348-365`, `server/src/mb.delivery_impl.cpp`.
- Что поправить: `nodeinfoDocument()` принимает `software_version` параметром (не `Mb::version`);
  `deliverActivity()` перенести в `mb.delivery` (HTTP POST через `mb.net`), `mb.federation`
  оставляет `signRequest`/`verifyRequest`/`SignedHeaders`.
- Критерии приёмки: `mb.federation` не импортирует `mb.core`/`mb.net`; доставка работает через
  `mb.delivery`; E2E федерации (подписи, доставка) зелёный.

#### C12. ABI: проверка версии при `dlopen` + синхронизация версии
- Severity: **P3**.
- Scope: `server/src/mb.plugins_impl.cpp:81-178`, `server/plugins/sdk/mb.plugin.cppm`,
  `docs/decisions/0005-addon-abi-and-contracts.md`, `docs/addons.md` §4/§10.
- Что поправить: добавить явную версию ABI (манифест/колбэк) и отклонять `.so` с несовместимой
  версией (N-1 допускается); привести ADR-0005 к фактическому `mb_plugin_abi = 3`.
- Критерии приёмки: `.so` с чужой мажорной версией не загружается с понятной ошибкой;
  `addons.md`/ADR/код согласованы (abi=3).

#### C13. `getParam` — заглушка (заявлен в ABI, но не работает)
- Severity: **P4**.
- Scope: `server/src/mb.plugins_impl.cpp:152`, `server/plugins/sdk/mb.plugin.cppm`.
- Что поправить: реализовать `getParam` (передавать параметры job импорта в `MbCtxV1` на время
  вызова) либо честно пометить TODO в доке и убрать из «реализовано».
- Критерии приёмки: аддон, читающий `param("config_json")`, получает значение; или
  документация явно помечает `getParam` как нереализованный.

#### C14. Модуль `mb.media` + единый LRU-кэш производных
- Severity: **P5/P6/P10**.
- Scope: новый `server/src/mb.media.{cppm,impl.cpp}`; выносятся
  `mb.http_core_impl.cpp:30-89` (transcode), `mb.http_media_impl.cpp:105-225` (preview),
  `mb.library.cppm:209-264` (cue split), `mb.http_core_impl.cpp:298-336` (artwork);
  `CMakeLists.txt`.
- Что поправить: единые `transcode()`, `buildPreview()`, `splitCue()`, `saveArtwork()` и один
  LRU-кэш с квотой (подчинить ему `data/preview`); `mb.http_*`/`mb.library`/`mb.cue` — тонкие клиенты.
- Критерии приёмки: ffmpeg-оркестрация в одном модуле; `data/preview` ограничен LRU/квотой;
  превью/транскод/сплит/обложки работают (E2E зелёный).

#### C15. ABI `httpGet` недостаточен → общий HTTP-колбэк
- Severity: **P7**.
- Scope: `server/plugins/sdk/mb.plugin.cppm:23-24`, `server/plugins/examples/telegrambot/src/telegrambot_addon.cpp:292-613`.
- Что поправить: добавить колбэк общего вида (method, url, headers, body) с тем же контрактом
  владения памятью; `telegrambot` переводится на него (убрать собственный TLS-стек).
- Критерии приёмки: `telegrambot` не содержит собственного HTTP/TLS-клиента; POST/headers
  проходят через ABI с таймаутами ядра.

#### C16. Capability `bot.telegram` и фильтр `notifyAll`
- Severity: **P8**.
- Scope: `docs/addons.md` §2, `server/src/mb.plugins_impl.cpp:380-394`,
  `server/plugins/examples/telegrambot/src/telegrambot_addon.cpp:688`.
- Что поправить: ввести `bot.telegram` (или переквалифицировать) в таксономию §2; фильтровать
  `notifyAll` по capability `bridge.*` (или явному флагу), чтобы уведомления получали только bridge.
- Критерии приёмки: `telegrambot` (не bridge) не получает `notify`-события; таксономия §2 полна.

#### C17. `?token=` — обезличить и (опционально) scoped media-токены
- Severity: **LOW/рекомендация** (P9).
- Scope: `server/src/mb.http_shared.hpp:64-67` (комментарий), `server/src/mb.http_impl.cpp:120-135`.
- Что поправить: заменить упоминание «Telegram-бот» на нейтральное «headerless-клиенты»;
  опционально — HMAC scoped media-токены (`exp` + `scope=stream|preview`) вместо owner-token в URL.
- Критерии приёмки: комментарии ядра не называют конкретный аддон; (если внедрено) `?token=`
  заменён на подписанный URL, owner-token не светится в query.

#### C18. Нейминг констант и модуля федерации
- Severity: **LOW** (P12/P14).
- Scope: `server/src/mb.cue_impl.cpp`, `mb.library.cppm`, `mb.watch_impl.cpp`, `mb.core.cppm`,
  `core/include/mbcore/offline.hpp`, `core/src/offline.cpp`, аддоны; `docs/architecture.md` §3.
- Что поправить: константы → `UPPER_SNAKE` (`FLAC_CUESHEET_FIXED`, `WATCH_MASK`, `IO_TIMEOUT_SECONDS`, …);
  унифицировать `mb.fed` vs `mb.federation` в доке (и разнести строку §3 про metadata).
- Критерии приёмки: нет `kXxx`-констант в перечисленных файлах (кроме задокументированных
  исключений); имя модуля федерации в доке едино.

### Блок D. Библиотека, метаданные, федерация (пробелы «желаемое ↔ реализовано»)

#### C19. Библиотека: дедуп/статус/индексы
- Severity: **MEDIUM** (t1 §2.2).
- Scope: `server/src/mb.library.cppm`, `server/src/mb.db.cppm`, `server/src/mb.http_core_impl.cpp`.
- Что поправить: дедуп по SHA-256+размер+длительность (сейчас только `trackExists(path)`);
  статус `missing` для пропавших файлов; поля `import_warnings`/`needs_enrich` в БД и `trackJson`;
  группировка альбомов `(album_artist|artist, album, release-MBID)`; формат-детект по содержимому
  (ffprobe) либо честно задокументировать «по расширению»; FTS5 (сейчас `LIKE`).
- Критерии приёмки: дубликаты по содержимому не индексируются; пропавший файл отмечен `missing`;
  JSON содержит `import_warnings`/`needs_enrich`; поиск без FTS5 хотя бы явно задокументирован.

#### C20. Метаданные: полный PATCH и защита ручных правок
- Severity: **MEDIUM** (t1 §2.2/§3.8-3.9, M1).
- Scope: `server/src/mb.http_core_impl.cpp:627-657`, `server/src/mb.db.cppm`.
- Что поправить: `PATCH /tracks/{id}/metadata` принимает `artists/album/mbids/artwork_url`
  (не молча игнорировать); завести `metadata_source` на поле и не перезаписывать ручные правки
  при `scope:"all"`.
- Критерии приёмки: PATCH меняет artists/album/mbids/artwork_url; автообогащение не
  перезаписывает вручную изменённые поля.

#### C21. Федерация: отправка `Create/Update/Delete` и `library.visibility`
- Severity: **MEDIUM** (t1 §2.5/§3.1, §3.15).
- Scope: `server/src/mb.http_federation_impl.cpp`, `server/src/mb.delivery_impl.cpp`.
- Что поправить: либо реализовать исходящие `Create(Track/Album/Playlist)`/`Update`/`Delete`
  (publish сейчас только `Listen`/`Like`), либо явно задокументировать «приём только»;
  добавить настройку `library.visibility` (публичность метаданных).
- Критерии приёмки: документация совпадает с кодом; либо исходящие активности работают в E2E
  двух инстансов, либо дельта явно помечена.

#### C22. Изоляция падающих аддонов и `formSchema`
- Severity: **MEDIUM** (t1 §2.3/§3.10-3.11).
- Scope: `server/src/mb.plugins_impl.cpp`, `server/plugins/sdk/`, `docs/addons.md`.
- Что поправить: try/catch на `runOp`, статус `crashed`, авто-деактивация после N падений
  (watchdog), `runtime: process`; поле `formSchema` в манифесте/`Provider`/`providerJson` для
  динамических конфиг-форм.
- Критерии приёмки: падение аддона не роняет сервер; `providerJson` отдаёт `formSchema`;
  статус-модель `[active, crashed, disabled]` согласована с openapi.

### Блок E. Мелочи ядра (LOW)

#### C23. Атомарный `claimDelivery` + backoff
- Scope: `server/src/mb.db.cppm:999-1029`; док `docs/federation.md:127,130`.
- Что поправить: атомарный claim (`UPDATE ... RETURNING` в транзакции); формула backoff
  `5*3^attempts` (5/15/45/135/405) либо поправить комментарий/док; согласовать «3 ретрая» vs «5 попыток».

#### C24. `parseRange` и 416
- Scope: `server/src/mb.http_shared_impl.cpp:207-232`, `server/src/mb.http_core_impl.cpp:109,118-128`.
- Что поправить: требовать токен `bytes=`; обрабатывать `total==0`; 416 → `application/problem+json`
  + `Accept-Ranges: bytes`.

#### C25. `addPlaylistTracks` и сироты favorites при GC
- Scope: `server/src/mb.db.cppm:888-902`, `server/src/mb.http_federation_impl.cpp:808-857`.
- Что поправить: поддержать `position` в `POST /playlists/{id}/items`; чистить/фильтровать
  `favorites` при удалении federated-треков GC.

#### C26. Constant-time Bearer
- Scope: `server/src/mb.http_shared_impl.cpp:141-146`.
- Что поправить: использовать `CRYPTO_memcmp` для Bearer-ветки (как уже для query-токена).

#### C27. Синхронизация «источника истины» схемы БД
- Severity: **документация** (t3 L4).
- Scope: `docs/architecture.md` §5, `server/src/mb.db.cppm:71-181`.
- Что поправить: привести таблицы §5 к фактической схеме (`albums` вместо `releases`, нет
  `artist_credits`/`track_artists`/`artwork`/`tokens`/`users`/`principals`, `plugins.config_json`,
  федеративные `activities/deliveries/followers/blocked_domains`) и явно перечислить отложенное.

#### C28. Синхронизация `openapi.yaml`
- Severity: **документация** (t1 §6).
- Scope: `docs/api/openapi.yaml`.
- Что поправить: `servers.url` без `/api/v1` для `/ws` и федеративных/`.well-known` маршрутов
  (или раздельные серверы); добавить недостающие маршруты (`favorites`, `plays/recent`,
  `recommendations`, `preview`, `profile`, `providers/{id}/search`, `jobs`, `library/enrich`,
  `federation/*`, `healthz`, `nodeinfo/2.1`); убрать/пометить нереализованные
  (`/auth/login`, `/library/artists/{id}`, `/library/years`, `/tracks/{id}`,
  `/library/organize`, `/packs/{id}/activate`); `PUT`→`PATCH` плейлистов; `progress` 0..100;
  `Job.status` `running`; `provenance` enum `local|federated:<actor>`.

---

## 5. Приоритизированные ТЗ фиксов — §ui (`ios/`)

Формат тот же. Рамка: плеер/мини-плеер/Now Playing/очередь/управление воспроизведением —
**основная функциональность** (не feature-freeze).

### Блок A. Граница «Swift — только UI» (до полировки)

#### U1. Data-race на непотокобезопасном `CoreClient`
- Severity: **КРИТИЧНО** (V1).
- Scope: `ios/MusicBox/App/MusicBoxApp.swift` (все `Task.detached`), `ios/MusicBox/Net/MBCore.swift`.
- Что поправить: сериализовать обращения — `CoreClient` актором/серийной очередью, либо
  гарантировать «один клиент = один поток», либо (лучше) потокобезопасность в `mbcore`;
  `@unchecked Sendable` заменить на проверяемую модель конкурентности.
- Критерии приёмки: параллельные `loadAlbums`+`loadFavorites` не входят в `handle` одновременно;
  нет data-race (Thread Sanitizer чисто).

#### U2. Избранное (кэш+синк) — в `mbcore`
- Severity: **HIGH** (V2).
- Scope: `ios/MusicBox/App/MusicBoxApp.swift`, `core/` (новый C-API).
- Что поправить: вынести состояние избранного и оптимистичный toggle (append/remove/resync) в
  `mbcore` (cached favorites + optimistic toggle с откатом); Swift — только `@Observable`-биндинг.
- Критерии приёмки: логика toggle/`isFavorite` не живёт в Swift; откат при ошибке работает.

#### U3. Seed рекомендаций — в `mbcore`/сервер
- Severity: **HIGH** (V3).
- Scope: `ios/MusicBox/App/MusicBoxApp.swift:193-208`.
- Что поправить: перенести выбор seed (`tracks[0]`) в `mbcore` или серверный эндпоинт
  «рекомендации для библиотеки».
- Критерии приёмки: Swift не выбирает seed; рекомендации приходят готовым DTO.

#### U4. Обложки и абсолютные URL — через `mbcore` (дисковый кэш)
- Severity: **HIGH** (V4/V5).
- Scope: `ios/MusicBox/Features/RemoteArtwork.swift`, `ios/MusicBox/App/MusicBoxApp.swift:55-58`, `core/`.
- Что поправить: добавить в `mbcore` API обложек (фетч + дисковый кэш + авторизация +
  абсолютные URL); удалить ручной `URLSession`/Bearer и `artworkURL(for:)`.
- Критерии приёмки: `RemoteArtwork` не делает HTTP; обложка кэшируется на диске; 401 не
  показывается заглушкой без retry; `cover_url` абсолютный.

#### U5. Токен — в Keychain; флаг онбординга — в `AppModel`
- Severity: **HIGH** (V6).
- Scope: `ios/MusicBox/App/MusicBoxApp.swift`, `RootView.swift`, `ConnectionView.swift`.
- Что поправить: `serverToken` в Keychain (не `UserDefaults`/iCloud); `serverSetupDone` в
  состоянии `AppModel`.
- Критерии приёмки: токен не в `UserDefaults`; онбординг-флаг не читается из `@State`-инициализатора.

#### U6. Оркестрация импорта и чтение файла — не на main/не в View
- Severity: **HIGH** (V7/V8).
- Scope: `ios/MusicBox/Features/ImportView.swift:82-114,88`, `core/`.
- Что поправить: job-поллинг с таймаутом/отменой — в `mbcore`/`AppModel`; `Data(contentsOf:)`
  заменить фоновым/потоковым чтением или передачей пути/потока в `mbcore`.
- Критерии приёмки: main-актор не блокируется чтением файла; поллинг отменяется при уходе
  с экрана; прогресс отображается.

### Блок B. Плеер и прослушивание (основная функциональность)

#### U7. Scrobble с устройства
- Severity: **HIGH** (PP7).
- Scope: `core/include/mbcore/capi.h`, `core/src/` (новый `mbcoreScrobble`), `ios/MusicBox/Player/PlayerState.swift`.
- Что поправить: добавить scrobble (`play`/`complete`) в `mbcore`/C-API и вызывать из `PlayerState`.
- Критерии приёмки: прослушивание с устройства наполняет `/plays/recent` и рекомендации.

#### U8. Плеер соответствует спеке «Сейчас играет»
- Severity: **HIGH** (PP1).
- Scope: `ios/MusicBox/Features/PlayerView.swift`, `PlayerState.swift`.
- Что поправить: полноэкранная обложка вместо заглушки `waveform`, blur-фон-расширение,
  синхронные тексты (по фазе), очередь-шит.
- Критерии приёмки: плеер показывает обложку + blur-фон + доступ к очереди.

#### U9. Слайдер прогресса/перемотка
- Severity: **HIGH** (PP2).
- Scope: `ios/MusicBox/Features/PlayerView.swift`, `PlayerState.swift`.
- Что поправить: использовать timeObserver → `Slider` прогресса + seek + отображение длительности.
- Критерии приёмки: перемотка работает, длительность отображается и озвучивается.

#### U10. KVO `AVPlayerItem.status`/`DidPlayToEndTime` + автопереход
- Severity: **MEDIUM** (PP4).
- Scope: `ios/MusicBox/Player/PlayerState.swift`.
- Что поправить: наблюдать `status`/`ended`, сбрасывать `isPlaying`, обрабатывать ошибки,
  автопереход к следующему треку.
- Критерии приёмки: ошибки не молчат; `isPlaying` сбрасывается по окончании; автопереход работает.

#### U11. Артворк и обработка аудио-сессии в Now Playing
- Severity: **MEDIUM** (PP5/PP6).
- Scope: `ios/MusicBox/Player/PlayerState.swift`.
- Что поправить: `MPMediaItemPropertyArtwork` в `nowPlayingInfo`; обработка
  `AVAudioSession.interruptionNotification`/`routeChangeNotification`.
- Критерии приёмки: локскрин с обложкой; звонок/смена маршрута не ломают воспроизведение.

#### U12. Контролы плеера: размеры/лейблы, мини-плеер
- Severity: **MEDIUM/LOW** (PP3/PP8).
- Scope: `ios/MusicBox/Features/PlayerView.swift`, `PlayerState.swift` (MiniPlayerView).
- Что поправить: play/pause без фиксированного `size(64)` (Dynamic Type) + `.accessibilityLabel`;
  мини-плеер с обложкой и прогрессом, позиционирование через `safeAreaInset` вместо
  хардкода `.padding(.bottom, 60)`, системная тень вместо кастомной поверх стекла.

### Блок C. Liquid Glass / HIG / экраны

#### U13. Liquid Glass на всех экранах; убрать самодельную прозрачность
- Severity: **HIGH** (G1/G6).
- Scope: все `ios/MusicBox/Features/*.swift`, `App/*.swift`.
- Что поправить: системные материалы/`glassEffect` на функциональном слое (хедеры, контролы,
  шиты); запрет самодельной `.opacity`/тени поверх стекла.
- Критерии приёмки: `glassEffect`/системные материалы не только на мини-плеере; нет
  фиксированных `.black.opacity` поверх стекла.

#### U14. Недостающие экраны: Поиск, Артист (фаза 1), «Добавить», «Настройки»
- Severity: **HIGH** (G5, R1).
- Scope: `ios/MusicBox/App/RootView.swift`, новые `Features/SearchView.swift`, `Features/ArtistView.swift`,
  `Features/ServerView.swift`, `Features/ProvidersView.swift`.
- Что поправить: Поиск (`.searchable`, `mbcoreSearch` готов) и Артист (`mbcoreArtists` готов) —
  сейчас; «Добавить музыку» (формы из `formSchema`) и «Настройки» (квоты/приватность/паки) —
  системными `Form`, без заглушек.
- Критерии приёмки: экраны Поиск/Артист работают на живом ядре; таб-бар соответствует модели
  экранов `ios.md` §3.

#### U15. Библиотека: сетки + сегменты + крупный заголовок
- Severity: **HIGH** (L1).
- Scope: `ios/MusicBox/Features/LibraryView.swift`.
- Что поправить: `LazyVGrid` обложек + `Picker`/сегменты (Альбомы/Артисты/Годы/Жанры), large title.
- Критерии приёмки: библиотека — главный экран с сетками, не `List` строк.

#### U16. Альбом: hero + параллакс + вибрация текста
- Severity: **HIGH** (A1/A2).
- Scope: `ios/MusicBox/Features/AlbumView.swift`.
- Что поправить: hero-заголовок (обложка edge-to-edge + `.glassEffect`/`.toolbarBackground` +
  параллакс), title/artist/year в hero, вибрация текста на обложке.
- Критерии приёмки: альбом открывается с обложкой-героем и параллаксом при скролле.

#### U17. Избранное и Лента: честные плитки и пустые состояния
- Severity: **HIGH** (F1/FE1).
- Scope: `ios/MusicBox/Features/FavoritesView.swift`, `FeedView.swift`.
- Что поправить: плитки «Альбомы/Треки/Плейлисты» ведут на избранные (фильтр), а не все объекты;
  «Лента пуста» показывается только при реальной пустоте.
- Критерии приёмки: избранные альбомы/плейлисты отображаются; лента не показывает «пусто»
  поверх контента.

### Блок D. Доступность / локализация / состояния / мелочи

#### U18. Локализация (String Catalog) ru/en
- Severity: **HIGH** (G3).
- Scope: все `ios/MusicBox/**` (`.xcstrings`/`Localizable`).
- Что поправить: вынести все пользовательские строки; заменить `error.localizedDescription`
  на локализованные сообщения + маппинг кодов.
- Критерии приёмки: нет захардкоженных строк в вью; интерфейс переключается ru/en.

#### U19. Per-resource состояние загрузки/ошибки
- Severity: **HIGH** (G2).
- Scope: `ios/MusicBox/App/MusicBoxApp.swift`, экраны.
- Что поправить: `enum LoadState` на коллекцию/per-screen вместо глобальных `isLoading`/`errorMessage`.
- Критерии приёмки: ошибка избранного не «протекает» в альбомы; параллельные загрузки не
  сбрасывают чужой спиннер.

#### U20. Тап-таргеты ≥44 pt и accessibility-лейблы
- Severity: **HIGH** (G4).
- Scope: `LibraryView.swift`, `FavoritesView.swift`, `AllTracksView.swift`, `PlaylistsView.swift`,
  `ProvidersView.swift`.
- Что поправить: `.frame(minWidth:44,minHeight:44)` + `.contentShape(Rectangle())` +
  `.accessibilityLabel` у сердечек и тумблеров.
- Критерии приёмки: все интерактивные элементы ≥44 pt и озвучиваются VoiceOver.

#### U21. Общий форматер длительности
- Severity: **MEDIUM** (G7).
- Scope: `AlbumView.swift`, `FavoritesView.swift`, `AllTracksView.swift`.
- Что поправить: один `Duration.formatted`/`DateComponentsFormatter` (часы+минуты+секунды),
  `.accessibilityValue` у длительностей.

#### U22. Providers/Import/Connection/Server/Profile — состояния и реальные данные
- Severity: **MEDIUM** (P1-P4, I3, C1-C3, S1, PF1-PF3).
- Scope: `ProvidersView.swift`, `ImportView.swift`, `ConnectionView.swift`, `ServerView.swift`,
  `ProfileView.swift`.
- Что поправить: accessibility-лейблы и откат тумблеров, конфиг-формы `formSchema`, статус/версия
  аддона, прогресс импорта + отмена поллинга, валидация URL + спиннер, реальные секции настроек
  вместо `PlaceholderScreen`, человекочитаемые подписи профиля.
- Критерии приёмки: экраны имеют loading/error/empty; тумблеры озвучены и откатываются;
  заглушки заменены рабочими секциями.

#### U23. Мелочи-антипаттерны
- Severity: **LOW**.
- Scope: `AlbumView.swift` (`.alert(isPresented: .constant)`), `RootView.swift` (`.tabItem`),
  `FeedView.swift` (сырой `playedAt.prefix(16)`), `FavoritesView.swift` (GeometryReader-компоновка).
- Что поправить: явный `@State` для алерта; `Tab` API; `Date`+`RelativeDateTimeFormatter`;
  стандартная компоновка вместо хрупкого `GeometryReader` 2/3+1/3.

---

## 6. Сводка правок `docs/roadmap.md`

Внесено в этой задаче (feature-freeze + исправление противоречий из t1 §5):

1. Добавлена рамка feature-freeze в шапку и разметка `🚫 FEATURE-FREEZE` на фазах 5/6/7,
   блоке «Опционально/на потом» и в «Статусе реализации» («Фазы 5–7»).
2. Исправлены взаимоисключающие статусы:
   - встроенный CUESHEET — «сделано» (исправлены «не сделано» в фазе 1 и cue-инкременте;
     `VORBIS_COMMENT` → FLAC metadata block 5);
   - WS-шина `/ws` — сделана (убрано из «не сделано» фазы 1);
   - `bridge.xmpp` — реальный транспорт сделан (убрано из «отложено»/«не сделано», инкремент
     описан корректно: TCP+SASL PLAIN+bind+presence, STARTTLS/pubsub — TODO);
   - Bandcamp — скрейпер сделан (осталось «отложено» только email-gate флоу);
   - Now Playing, офлайн-менеджер, iOS-CI — сделаны (убрано из «не сделано» фазы 1);
   - `mb_plugin_abi` 2 → 3;
   - цель iOS 18.0 → iOS 26.0.
3. Обновлён «Остаток по приоритетам» (cue/WS/Bandcamp убраны, фазы 5–7 — feature-freeze).
4. В журнал инкрементов добавлена запись «Ревизия и feature-freeze (2026-12-05)».

---

## 7. Рекомендуемый порядок выполнения (для планировщика)

1. **P0:** C1 (playlists), C2 (shell), C3 (detached), C4 (SSRF) — контракт/безопасность.
2. **P1:** U1 (data-race), U2–U6 (граница Swift→mbcore), C5–C9 (транскод/HTTP/API).
3. **P2:** C10–C18 (модульность: MB-контракт, mb.fed, ABI, mb.media, capability).
4. **Прослушивание:** U7–U12 (плеер/Now Playing/scrobble — основная функциональность).
5. **Полировка UI:** U13–U17 (Liquid Glass/экраны), U18–U23 (доступность/локализация).
6. **Доки-синхронизация:** C27/C28 (openapi, architecture §5), + `docs/decisions/0005` (ABI),
   `docs/addons.md` §2/§4/§6.
7. Feature-freeze (фазы 5–7) — работы не планируются.

---

## 8. Статус закрытия фиксов (2026-12-05, после ревью)

Реализация и ревью завершены, все фиксы основной функциональности закрыты:

- **§core C1–C28** — реализовано (t6 + repair t12), ревью pass (t9→t13): безопасность
  (C2 fork/execv без shell, C3 try/catch detached-потоков, C4 SSRF-guard/лимиты/TTL-кэш),
  надёжность (C6 таймауты 30с, C5 LRU-кэш транскодов, C7/C8/C22 изоляция аддонов +
  formSchema/статус-модель `[active,crashed,disabled]`), модульность (C10
  MetadataCandidate-контракт, C11 mb.federation без зависимостей ядра, C15 ABI httpRequest;
  C14/C19 явно задокументированы), API/mbcore (C1 playlists raw-array, C9 пагинация,
  C20 metadata_source, C28 openapi) и нейминг C17/C18.
- **§ui U1–U23** — реализовано (t7 + repair t14), ревью pass (t10→t15): U1 CoreClient→actor,
  U2/U3/U4/U7 избранное/рекомендации/обложки/scrobble в mbcore, U5 Keychain, U6 импорт в
  моделях, U8–U12 плеер (очередь/up-next, синхронные LRC, автопереход, Now Playing,
  мини-плеер), U13–U17 Liquid Glass/Поиск/Артист, U18–U23 доступность/локализация.
- **C-API для плеера** — mbcoreQueueSetTracks/Current/Next/Previous, mbcoreLyrics,
  mbcorePacks, mbcoreQuotas (t16, ревью t17 pass).
- Сборка server/core, ctest 6/6, `scripts/e2e-plugins.sh` — зелёные; `git diff --check` чист.

Остаток (вне основной функциональности, вне ревизии): Telegram MTProto-импорт, AcoustID,
fed-клиент/UI «Друзья», экран «Для тебя»; фазы 5–7 — 🚫 feature-freeze.
