# Аудит модульности MusicBox

- **Дата:** 2026-12-05
- **Аудитор:** `modularity-auditor`
- **Скоуп:** соответствие модульной политике `docs/architecture.md` §3/§9, `docs/addons.md` §1–2/§4/§10, `decisions/0005-addon-abi-and-contracts.md`, `decisions/0006-federation.md`.
- **Метод:** чтение исходников `server/src`, `server/plugins/sdk`, `server/plugins/examples/*`, `core/`, `ios/` и сверка с документацией. Код не изменялся.

## Резюме

Модульная политика соблюдается на уровне **реестра аддонов и конфигурации провайдеров**:
`mb.plugins` знает только capability-имена и generic-колбэки, конфиг провайдера хранится
как непрозрачный `config_json` и отдаётся аддону через `configure()` — это соответствует
`addons.md` §3a/§5. Основные дефекты сконцентрированы в трёх местах:

1. **Метаданные-контракт провайдеров утекает в ядро** — `mb.http_core_impl.cpp` разбирает
   MusicBrainz-специфичные формы (`candidates`, `artist-credit[].name`, `release_mbid`) вместо
   документированного контент-контракта.
2. **`mb.federation` зависит от `mb.core`/`mb.net`**, нарушая объявленную границу «ноль
   зависимостей от внутренностей ядра».
3. **ABI v1 не проверяется при загрузке и не доведён до заявленного состояния**
   (нет проверки `mb_plugin_abi`, `getParam` — заглушка, `httpGet` — только GET без заголовков).

Свежие серверные изменения, мотивированные Telegram-ботом (`/preview`, `?token=`), **сами по
себе generic-ны** по семантике, но размещены не в том слое (ffmpeg-оркестрация в HTTP-слое,
четвёртый бесквотный кэш `data/preview`), а комментарии ядра называют аддон по имени. Конкретный
рефакторинг — в разделе «Разбор свежих изменений» ниже.

---

## 1. Приоритизированные находки

Приоритеты: **P1** — критично для модульной политики, чинить до расширения аддонов;
**P2** — важно для заявленной границы/ABI; **P3** — низкий риск/косметика.

### P1. MusicBrainz-специфика в ядре метаданных (утечка аддона в ядро)

**Где:**
- `server/src/mb.http_core_impl.cpp:202-245` — `firstEnrichCandidate()` принимает
  `{"candidates":[...]}` (MusicBrainz) и `{"cards":[...]}` (mock), а также поля
  `artistName`, `albumName`, `artist-credit[].name`, `release_mbid`, `date`.
- `server/src/mb.http_core_impl.cpp:298-336` — `fetchCoverForTrack()` шлёт провайдеру
  `metadata.artwork` запрос `{"kind":"cover","release_mbid":...}` и ждёт `cover_url`.
- `server/src/mb.http_core_impl.cpp:340-374` — `fetchLyricsForTrack()` шлёт
  `{"kind":"lyrics","artist","title","album"}` и ждёт `plain`/`synced`/`source`.

**Проблема.** `addons.md` §6 определяет контент-контракты (`SearchResults`, `ReleaseCard`,
`TrackListItem`, `RecommendationCard`, …), но **контракта «кандидат метаданных/обогащения» нет**.
Вместо этого ядро захардкодило *ad-hoc* форму ответа конкретного аддона `org.musicbox.musicbrainz`
(`musicbrainz_addon.cpp:76-108` реально возвращает `candidates`, `artist-credit`, `release_mbid`).
Это ровно тот случай, который запрещает политика: «ядро знает только capability-имена и
generic-контракты»; здесь ядро знает **форму данных провайдера**.

**Требуемое исправление:**
1. Завести в SDK нормализованный контракт, например `MetadataCandidate` (title, artist, album,
   year, genre, `external_id`/`release_id` — а не `release_mbid`) и `CoverFetch`/`LyricsFetch`
   (kind + candidate-поля), и описать его в `addons.md` §6.
2. Перенести маппинг MusicBrainz (`artist-credit[].name`, `releases[0].id` → `release_mbid`,
   `date` → year) внутрь `musicbrainz_addon.cpp`: аддон возвращает уже нормализованный контракт.
3. Ядро (`firstEnrichCandidate` и вызовы `metadataFetch`) читает только документированные поля;
   ключ обложки — не `release_mbid`, а непрозрачный `external_id` из кандидата (для CAA аддон
   сам маппирует MBID; для другого провайдера — свой идентификатор). Это сохранит композицию
   capability без привязки ядра к MusicBrainz.

---

### P2. Граница `mb.federation`: зависимость от ядра (`mb.core`, `mb.net`)

**Где:**
- `server/src/mb.federation_impl.cpp:14-15` — `import mb.core; import mb.net;`
- `server/src/mb.federation_impl.cpp:144` — `Mb::version` (из `mb.core`)
- `server/src/mb.federation_impl.cpp:348-365` — `deliverActivity()` вызывает `Mb::httpPost` (из `mb.net`)

**Проблема.** `architecture.md` §3: «Граница `mb.fed`: … публичный API (`mb.fed.*`), ноль
зависимостей от внутренностей ядра (только события из `mb.events` и контракты)»; то же —
ADR-0006 п.5. Сейчас модуль федерации тянет `mb.core` (конфиг) и `mb.net` (сетевой клиент ядра).
При выделении в отдельный проект (фаза 7) обе зависимости придётся разрывать.

**Требуемое исправление:**
1. `nodeinfoDocument()` — принимать `software_version` параметром (или полем `FederationConfig`),
   а не читать `Mb::version`.
2. `deliverActivity()` вынести из `mb.federation` в `mb.delivery` (это и есть core-адаптер,
   который уже зависит от `mb.core`/`mb.db`/`mb.federation`): `mb.federation` оставляет только
   `signRequest`/`verifyRequest`/`SignedHeaders`, а собственно HTTP POST делает `mb.delivery`
   через `mb.net`. Тогда `mb.federation` станет чистым: OpenSSL + std + JSON-LD + подписи.

---

### P3. ABI не проверяется при загрузке; версия рассинхронизирована

**Где:**
- `server/src/mb.plugins_impl.cpp:81-178` (`loadFile`) — есть `dlopen`, проверка `mbPluginEntry`,
  разбор манифеста, но **нет сравнения `mb_plugin_abi`** (и нет поля `abi` в манифесте).
- `server/plugins/sdk/mb.plugin.cppm:17` — `mb_plugin_abi = 3`.
- `docs/decisions/0005-addon-abi-and-contracts.md:39` — «…помечен `mb_plugin_abi = 2`».
- `docs/addons.md:211` — «Загрузка: `plugins/*.so`, dlopen, проверка `mbPluginEntry` и `abi`».

**Проблема.** Документация и решение не совпадают с кодом (2 vs 3), и главное — ядро
**загружает любой `.so` с валидной `mbPluginEntry`**, не сверяя версию ABI. Это прямое нарушение
`addons.md` §4/§5/§10 («мажорная несовместимость → `mb_plugin_v2` + `abi` в манифесте», «ядро
поддерживает N-1»).

**Требуемое исправление:**
1. Добавить в `MbPluginV1`/манифест явную версию (например `abi` в манифесте или
   `abiVersion()`-колбэк) и в `loadFile` отклонять `.so` с несовместимой версией (N-1 допускается).
2. Привести ADR-0005 к фактическому значению (`3`) и синхронизировать с `addons.md` §4.

---

### P4. `getParam` задокументирован, но не реализован (заглушка)

**Где:**
- `server/src/mb.plugins_impl.cpp:152` — `plugin->ctx.getParam = [](MbCtxV1*, const char*) -> const char* { return nullptr; };`
- `server/plugins/sdk/mb.plugin.cppm:27` и `docs/addons.md` §4 — `getParam` описан как
  «параметр job (nullptr если нет)».
- `server/plugins/examples/telegrambot/src/telegrambot_addon.cpp:712-724` — аддон реально пытается
  читать `param("config_json")`/`param("token")`/… как канал параметров.

**Проблема.** Часть публичного ABI не работает: любой аддон, полагающийся на `getParam`, получит
пустоту. Это «ABI соответствует addons.md §4/§10» не выполняется по факту.

**Требуемое исправление:** либо реализовать `getParam` (передавать параметры job импорта в
`MbCtxV1`, храня их в `Loaded` на время вызова), либо честно пометить `getParam` в доке как
TODO и убрать из «реализовано»-таблицы до реализации. Сейчас док де-факто вводит авторов в заблуждение.

---

### P5. Медиа-оркестрация (ffmpeg) размазана и дублируется; модуля `mb.media` нет

**Где:**
- `server/src/mb.http_core_impl.cpp:30-89` — `streamTranscoded()` (ffmpeg ALAC/AAC).
- `server/src/mb.http_media_impl.cpp:105-225` — `servePreview()` (ffmpeg m4a/mp3 + кэш).
- `server/src/mb.library.cppm:209-264` — cue-разделение через ffmpeg (`data/split`).
- `server/src/mb.http_core_impl.cpp:298-336` — скачивание/запись обложек (`data/art`).
- `architecture.md` §3 заявляет модуль `mb.media` («оркестрация ffmpeg: транскод ALAC/AAC, cue,
  обложки, LRU-кэш производных»), но **в исходниках `mb.media` отсутствует** (в `CMakeLists.txt`
  его нет).

**Проблема.** Новый `/preview` добавляет **третью** копию паттерна «ffmpeg через `shellQuote` +
`std::system` + каталог кэша» в HTTP-слой. Это не утечка аддона, но нарушение модульной границы
«HTTP — только роутинг/middleware», и дублирование ffmpeg-логики уже заметно.

**Требуемое исправление:** выделить `mb.media` с едиными `transcode()`, `preview()`,
`splitCue()`, `fetchArtwork()` и одним LRU-кэшем производных; `mb.http_*` и `mb.library`/`mb.cue`
становятся тонкими клиентами этого модуля. (Это заодно закрывает P6.)

---

### P6. Кэш `data/preview` вне политики хранения (без LRU/квоты/GC)

**Где:**
- `server/src/mb.http_media_impl.cpp:107-110` — `data/preview`.
- `server/src/mb.http_media_impl.cpp:146-149` — `Cache-Control: public, max-age=3600`, отдача файла.
- `architecture.md` §5 — перечислены `data/art`, `data/split`, `data/cache` (LRU, квота 20 ГБ),
  `data/staging`; **`data/preview` отсутствует**.

**Проблема.** Превью-кэш не ограничен ни квотой, ни LRU-вытеснением, ни GC: со временем
`data/preview/<id>-<fmt>-10s.<ext>` растёт неограниченно. Для «generic-полезного» эндпоинта это
нарушение эксплуатационной политики (`architecture.md` §5/§8).

**Требуемое исправление:** подчинить `data/preview` общему LRU/квоте `mb.media` (в рамках P5) или
минимум — добавить каталог в политику хранения и внедрить вытеснение по возрасту/размеру.

---

### P7. ABI `httpGet` недостаточен → аддоны тащат собственный HTTP/TLS-стек

**Где:**
- `server/plugins/sdk/mb.plugin.cppm:23-24` — только `httpGet(url, user_agent)`.
- `server/plugins/examples/telegrambot/src/telegrambot_addon.cpp:15-17` (комментарий) и `:292-613` —
  собственный HTTP/1.1+TLS-клиент на OpenSSL (≈300 строк) только ради POST и заголовков.
- `server/plugins/examples/xmpp/src/xmpp_addon.cpp:20-36` — сырые POSIX-сокеты (легитимно для XMPP),
  но также свой base64 и сетевой слой.

**Проблема.** `addons.md` §4/§10 заявляет ABI v1 «доведён до целевого состава», а на практике
реальный bridge/bot-аддон вынужден обходить ABI и реализовывать сеть сам (POST + `Authorization`).
Это размножает TLS/HTTP-код по аддонам и обходит политику безопасности ядра (таймауты,
сертификаты, лимиты).

**Требуемое исправление:** расширить ABI колбэком общего вида (method, url, headers, body) с тем
же контрактом владения памятью, что и `httpGet`; тогда `telegrambot` перестанет нести свой TLS.
Формально — это новая мажорная/минорная версия ABI; зафиксировать в `addons.md` §4/§10 и ADR-0005
(сейчас внешних потребителей нет, поэтому ревизия на месте допустима).

---

### P8. Capability `bot.telegram` вне таксономии; `notifyAll` не фильтрует по capability

**Где:**
- `server/plugins/examples/telegrambot/src/telegrambot_addon.cpp:688` — `"capabilities": ["bot.telegram"]`.
- `docs/addons.md` §2 — таблица capability-классов **не содержит** `bot.telegram`;
  `docs/addons.md` §3a и `docs/telegram-bot.md` его используют.
- `server/src/mb.plugins_impl.cpp:380-394` — `notifyAll()` вызывает `ops.notify` у **всех**
  включённых аддонов, не проверяя capability `bridge.*`.

**Проблема.** Несогласованная таксономия capability + отсутствие фильтра: аддон с `bot.telegram`
(не bridge) получает все `notify`-события (что видно по его же `notify()` в
`telegrambot_addon.cpp:762-770`). Ядро остаётся generic-ным, но модель capability требует фиксации.

**Требуемое исправление:** ввести `bot.telegram` (или переквалифицировать аддон в
`import.source`/`metadata.*`) в `addons.md` §2 и фильтровать `notifyAll` по capability
`bridge.*` (или явному флагу), чтобы события доставки получали только bridge-аддоны.

---

### P9. `?token=` для `stream`/`preview`: generic-реализация, но мотивирована аддоном

**Где:**
- `server/src/mb.http_impl.cpp:120-135` — медиа-гейт: Bearer → подпись → query-токен.
- `server/src/mb.http_shared.hpp:64-67` — комментарий «…например, Telegram-бот».
- `server/src/mb.http_media_impl.cpp:240-257` — `mediaQueryTokenAuthorized` (constant-time).

**Оценка.** Семантически это **generic**-возможность («публичное медиа для клиентов без
заголовков») и по праву живёт в ядре: она ограничена ровно двумя GET-маршрутами и сравнивает
токен в постоянное время. Утечкой аддона не является. Два замечания:
1. В комментариях ядра назван конкретный аддон (`Telegram-бот`) — стоит заменить на нейтральное
   «headerless-клиенты», чтобы ядро не фиксировало аддон-мотивацию.
2. Секрет в query — это raw owner-token (`cfg.token`); риск утечки через логи/referrer уже отмечен
   в `docs/telegram-bot.md:69-70`.

**Предлагаемый рефакторинг (если усилить):** заменить `?token=<owner_token>` на короткоживущие
scoped media-токены (HMAC подписанный URL с `exp` + `scope=stream|preview`), выдаваемые
авторизованным клиентом через `/api/v1/media-tokens`. Тогда в URL не светится владельческий
Bearer, и каждый потребитель (iOS, Telegram-бот, федеративный подписчик) получает свой тип
доступа. Ядро остаётся generic (проверка подписи), а аддон передаёт подписанный URL.

---

### P10. `/api/v1/tracks/{id}/preview` — generic по сути, не в том слое

**Где:** `server/src/mb.http_media_impl.cpp:269-282` (роут), `:157-225` (генерация).

**Оценка.** 10-секундное превью — легитимная возможность ядра (полезно не только Telegram, но и
iOS/Web), поэтому **не является** аддон-утечкой. Проблема — в размещении (см. P5/P6): ffmpeg-генерация
и кэш реализованы прямо в HTTP-модуле вместо `mb.media`. Рефакторинг тот же, что в P5.

---

### P11. Конфиги провайдеров — соответствие подтверждено (нарушений нет)

**Где:**
- `server/src/mb.plugins_impl.cpp:154-156` — чтение `pluginEnabled`/`pluginConfig`; `:282-305` —
  `setConfig` применяет через `configure()` и хранит в БД; `:162-165`/`:315-318` — apply при
  init/enable.
- `server/src/mb.http_media_impl.cpp:654-695` — `GET/PATCH /providers/{id}/config` (generic).
- `server/src/mb.db.cppm:156,194,406-427` — таблица `plugins` + `config_json`.

**Вывод:** конфиги провайдеров вынесены из ядра полностью; ядро видит только непрозрачный JSON.
Соответствует `addons.md` §3a/§5 и ADR-0005. Замечаний нет.

---

### P12. Нейминг констант: `kCamelCase`/`k_snake` вместо UPPER_SNAKE

**Где (выборочно):**
- `server/src/mb.cue_impl.cpp:46-49` — `kFlacCuesheetFixed`, `kFlacTrackFixed`,
  `kFlacIndexPointFixed`, `kFlacLeadOutTrack`.
- `server/src/mb.library.cppm:37` — `k_extensions`.
- `server/src/mb.watch_impl.cpp:17` — `watch_mask`.
- `server/src/mb.core.cppm:8` — `version` (экспортируется как `Mb::version`).
- `core/include/mbcore/offline.hpp:33` — `kDefaultQuotaBytes`; `core/src/offline.cpp:15-17` —
  `kStateReady`, `kStateFailed`, `kManifestTmpName`.
- `server/plugins/examples/telegrambot/src/telegrambot_addon.cpp:50-62` — `kIoTimeoutSeconds` и др.;
  `server/plugins/examples/xmpp/src/xmpp_addon.cpp:43,61` — `kStepTimeoutMs`, `kTable`.

**Проблема.** `architecture.md` §9: «Константы и макросы — UPPER_SNAKE». Правило едино для
сервера, ядра клиента и аддонов; перечисленные идентификаторы — Google-стиль `kXxx`/`k_xxx`.

**Требуемое исправление:** переименовать в `UPPER_SNAKE` (`FLAC_CUESHEET_FIXED`,
`WATCH_MASK`, `DEFAULT_QUOTA_BYTES`, `IO_TIMEOUT_SECONDS`, …). `Mb::version` — либо оставить как
экспортируемый API-идентификатор и задокументировать исключение, либо переименовать в
`MB_VERSION` (учитывая, что это часть семантической версии в NodeInfo).

---

### P13. Дублирование C-API в iOS-мосту

**Где:** `ios/MusicBox/Bridge/MbcoreC.h:4` уже включает `mbcore/capi.h`, а `:7-18` повторно
объявляет `mbcoreTracks`, `mbcorePlaylists`, … (все они уже объявлены в
`core/include/mbcore/capi.h:41-77`).

**Проблема.** Дублирование объявлений ведёт к расхождению сигнатур при эволюции C-API.

**Требуемое исправление:** оставить только `#include "mbcore/capi.h"`; убрать зеркальные
объявления из `MbcoreC.h`.

---

### P14. Номенклатура модуля федерации: `mb.fed` vs `mb.federation`

**Где:**
- Код: `server/src/mb.federation.cppm`, `mb.federation_impl.cpp`, `mb.http_federation_impl.cpp`,
  `mb.delivery.cppm:7`.
- `architecture.md` §3: строка 49 упоминает `mb.federation` (причём со смешанной ответственностью
  «WebFinger/Actor/Signatures/inbox/outbox; поиск метаданных…»), строка 52 — `mb.fed`, а абзац
  про границу — `mb.fed`. ADR-0006 — `mb.fed`.

**Проблема.** Документация противоречит сама себе и коду (код выбрал `mb.federation`); строка 49
таблицы смешивает федерацию с metadata-аддонами.

**Требуемое исправление:** унифицировать имя модуля (рекомендую `mb.fed` — оно в ADR и в
граничном абзаце) и поправить строку таблицы §3, разнеся федерацию и `metadata.*` по разным
строкам.

---

## 2. Разбор свежих серверных изменений (задание п. 5)

| Изменение | Generic или утечка? | Где | Вердикт |
|---|---|---|---|
| `GET /api/v1/tracks/{id}/preview` | Generic по семантике (10-сек превью полезно и iOS), но ffmpeg-оркестрация и кэш размещены в HTTP-слое | `mb.http_media_impl.cpp:105-225,269-282` | не утечка; нужен перенос в `mb.media` (P5) + квота кэша (P6) |
| `?token=` для `stream`/`preview` | Generic-механизм «query-токен для headerless-клиентов», ограничен двумя маршрутами, constant-time | `mb.http_impl.cpp:120-135`, `mb.http_media_impl.cpp:240-257` | приемлемо; убрать упоминание Telegram из комментариев (P9); опционально — scoped media-токены |
| Конфиги провайдеров (`config_json` + `configure()`) | **Полностью generic**, нарушений нет | `mb.plugins_impl.cpp`, `mb.db.cppm`, `mb.http_media_impl.cpp:654-695` | соответствует политике (P11) |

### Конкретный план рефакторинга (рекомендация)

1. **Вынести медиа-оркестрацию** (P5/P6/P10): создать `mb.media` с API
   `transcodeStream`, `buildPreview`, `splitCue`, `saveArtwork`, единым LRU-кэшем и квотой.
   `mb.http_core_impl.cpp`/`mb.http_media_impl.cpp` оставить только валидацию `fmt` и отдачу
   файла/потока; `mb.library`/`mb.cue` — вызывать `mb.media` вместо `std::system("ffmpeg …")`.
2. **Убрать MB-специфику из ядра** (P1): определить `MetadataCandidate`/`CoverRequest`/
   `LyricsRequest` контракты в SDK, перенести маппинг в `musicbrainz_addon`/`coverart_addon`.
3. **Разорвать зависимости `mb.federation`** (P2): `mb.fed` возвращает только подписанные
   заголовки; доставку делает `mb.delivery` через `mb.net`; `version` передаётся параметром.
4. **Завершить ABI** (P3/P4/P7): проверка версии при `dlopen`; реализовать `getParam` (или
   удалить из контракта); добавить общий HTTP-колбэк (method/headers/body), чтобы `telegrambot`
   отказался от собственного TLS-стека. Зафиксировать `mb_plugin_abi` и обновить ADR-0005.
5. **Навести порядок в таксономии capability** (P8) и **нейминге** (P12/P14).

---

## 3. Что проверено и признано корректным

- Реестр `mb.plugins` не содержит аддон-специфики: только `dlopen`, манифест, capability-строки
  и generic-колбэки (`mb.plugins.cppm`, `mb.plugins_impl.cpp`).
- Таблицы БД `plugins`/`plugin_config` хранят конфиг как непрозрачный JSON (`mb.db.cppm`).
- `mb.events` — чистая шина без аддон-знаний (`mb.events.cppm`).
- В `mb.core`/`mb.library`/`mb.db`/`mb.jobs` не найдено endpoint'ов/кредов/логики
  telegram/xmpp/lastfm/musicbrainz.
- С-API `mbcore` соблюдает нейминг §9 (`mbcore*`, `MBCORE_OK`, `MbcoreClient`).
- Swift: типы PascalCase, методы/переменные camelCase (`ios/MusicBox/**`); бизнес-логика в
  `mbcore`, в Swift — только UI/декодирование JSON/AVFoundation-обвязка.
