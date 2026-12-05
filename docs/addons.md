# Аддон-движок

> Ключевое архитектурное требование: новые источники загрузки и метаданных — активируемые
> модули; включаешь на сервере — функционал появляется и в телефоне **без обновления приложения**.

## 1. Разделение ответственности

| Слой | Что это | Как попадает к клиенту |
|---|---|---|
| **Аддоны сервера** | `.so` (или процессы), реализуют capability | опосредованно: через API-контракты и `providers` |
| **Контент-контракты** | стандартизированные JSON-типы данных, которые заполняют аддоны | `GET /providers` + обычные эндпоинты |
| **Паки** | клиентские расширения UI: шейдер-паки, темы | `GET /packs` (после авторизации), активация на клиенте |

**Аддон не знает о UI.** Он возвращает данные контрактного типа (`SearchResults`, `FeedSection`…),
а как их показать — решает приложение/сервер: списком по поисковому запросу, карточками в ленте,
свайпаемыми горизонтальными секциями. Рендер всегда нативный, по HIG.

## 2. Capability-классы

| Capability | Назначение | Примеры аддонов |
|---|---|---|
| `import.source` | источник загрузки музыки | bandcamp, telegram, url, watch/upload (ядро) |
| `metadata.lookup` | поиск метаданных по MBID/тексту | musicbrainz, deezer, itunes |
| `metadata.fingerprint` | акустический отпечаток → MBID | acoustid (chromaprint) |
| `metadata.artwork` | обложки | coverartarchive |
| `metadata.lyrics` | тексты (обычные/синхро) | lrclib |
| `scrobble` | скробблинг воспроизведения | lastfm |
| `recommend` | рекомендации | lastfm |
| `bridge.telegram` / `bridge.xmpp` | коммуникации наружу (класс **bridge**) | telegram-notify, xmpp-user-tune |
| `bot.telegram` | инлайн-бот/поиск вне библиотеки (класс **bot**) | telegrambot |
| `hub.provider` | внешние источники подборок/хабов | (фаза 6+) |

Класс **bridge** (§7) слушает события шины `mb.events` и доставляет их во внешние системы;
музыку не скачивает и в ядро не входит.

## 3. Манифест аддона

Экспортируется аддоном (`MbPluginV1::manifestJson()`), JSON:

```json
{
  "schema": 1,
  "abi": 3,
  "id": "org.musicbox.addon.bandcamp",
  "name": "Bandcamp",
  "version": "1.0.0",
  "capabilities": ["import.source"],
  "configSchema": {
    "type": "object",
    "properties": {
      "download_delay_ms":  {"type": "integer", "default": 500},
      "email":              {"type": "string",  "format": "email"}
    }
  },
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": false
}
```

Поля: `permissions` ∈ {network, fs-ro, fs-rw, exec}; `runtime` ∈ {`shared` (`.so`, dlopen),
`process` (отдельный процесс, v2)}; `configSchema` — JSON Schema для экрана настроек.

## 3a. Готовые аддоны в репозитории

| Аддон | Capability | Файл |
|---|---|---|
| `org.musicbox.musicbrainz` | `metadata.lookup` | server/plugins/examples/musicbrainz |
| `org.musicbox.coverart` | `metadata.artwork` (URL CAA) | server/plugins/examples/coverart |
| `org.musicbox.lrclib` | `metadata.lyrics` | server/plugins/examples/lrclib |
| `org.musicbox.lastfm` | `scrobble`, `recommend` (md5-подпись) | server/plugins/examples/lastfm |
| `org.musicbox.urlimport` | `import.source` (прямые ссылки → staging) | server/plugins/examples/urlimport |
| `org.musicbox.bandcamp` | `import.source` (страница Bandcamp → staging: og:audio / mp3-128) | server/plugins/examples/bandcamp |
| `org.musicbox.telegrambot` | `bot.telegram` (инлайн-поиск, 10-сек превью) | server/plugins/examples/telegrambot |
| `org.musicbox.example.mock` / `fixtures` | демо-аддоны для E2E | server/plugins/examples |

**Telegram-бот (`org.musicbox.telegrambot`).** Пользователь пишет `@musicbox-server-bot <запрос>`
в любом чате — бот отвечает inline-результатами: плашка с 10-секундным превью
(`GET /api/v1/tracks/{id}/preview?token=…`) и кнопка «Открыть на сервере» на `/stream`. Работает
через Bot API (`getUpdates` long-poll 25 c → `answerInlineQuery`), без вебхука и публичного
HTTPS у сервера. Конфиг аддона: `token` (бот-токен из @BotFather), `server_url` (адрес MusicBox
для поиска, напр. `http://192.168.1.10:18080`), `server_token` (Bearer-токен MusicBox) и
`public_url` (публичный адрес сервера для ссылок; по умолчанию `server_url`). Без `token`
поллинг не запускается — аддон пишет в лог `telegrambot: no token, idle` и в сеть не ходит.

## 4. ABI v1 — модуль SDK + `extern "C"` точка входа

SDK — **обычный именованный модуль** `mb.plugin` (без C-заголовка, без фасада, без макросов —
сервер живёт на Linux, `visibility`-атрибут пишется прямо в коде). Через границу **не ходят**
STL-объекты и исключения — только POD-типы и C-строки; версия — `mb_plugin_abi` (constexpr);
мажорная несовместимость → `mb_plugin_v2` + `abi` в манифесте. Ниже — **фактический ABI
(реализовано)**; планируемые расширения отмечены отдельно.

```cpp
/* mb.plugin.cppm (SDK, поставляется ядром) — текущая версия */
export module mb.plugin;

export inline constexpr int mb_plugin_abi = 3;

export struct MbCtxV1 {
    void* user_data;
    /* Сеть для аддона: GET с таймаутами/редиректами; тело/ошибка — malloc, освобождает аддон. */
    int  (*httpGet)(MbCtxV1*, const char* url, const char* user_agent,
                    char** body, size_t* body_len, int* status, char** err);
    void (*log)(MbCtxV1*, int level, const char* msg);    /* 0=info 1=warn 2=error */
    int  (*jsonEmit)(MbCtxV1*, const char* json);         /* событие в mb.events */
    const char* (*getParam)(MbCtxV1*, const char* key);   /* параметр job (nullptr если нет) */
};

export struct MbPluginV1 {
    const char* (*manifestJson)(void);                    /* манифест §3 */
    int  (*init)(MbCtxV1* ctx);                           /* 0 = ok */
    int  (*configure)(MbCtxV1* ctx, const char* json);    /* конфиг из БД (config_json) */
    void (*shutdown)(MbCtxV1* ctx);
    /* операции по capabilities — таблица колбэков: */
    struct {
        int (*metadataSearch)(MbCtxV1*, const char* query_json, char** out_json, char** err);
        int (*metadataFetch)(MbCtxV1*, const char* mbids_json, char** out_json, char** err);
        int (*importSubmit)(MbCtxV1*, const char* params_json, const char* staging_dir,
                            char** job_json, char** err);
        int (*scrobble)(MbCtxV1*, const char* event_json, char** err);
        int (*recommend)(MbCtxV1*, const char* query_json, char** cards_json, char** err);
        int (*notify)(MbCtxV1*, const char* event_json, char** err);
    } ops;
};

export using MbPluginEntryFn = const MbPluginV1* (*)(void);

export {
    extern "C" const MbPluginV1* mbPluginEntry(void);   /* C-линковка — только здесь */
}
```

Правила: строки, отданные через `char**`, освобождает вызывающий (`free`); ошибки — коды +
`err`-строки (никаких исключений через границу); колбэки — без блокировок дольше сетевого
таймаута (иначе аддон считается зависшим: ядро шлёт отдельный watchdog).

**Планируемые расширения ABI (не реализованы):** после первого релиза SDK — только новые
типы/версии; сейчас идёт ревизия на месте (внешних потребителей нет).

**Статус ABI (сверка с кодом):**

| Поле | Статус |
|---|---|
| `httpGet` (в `MbCtxV1`) | реализовано: ядро выполняет GET через `mb.net` (таймауты, редиректы); используется examples/fixtures |
| `metadataSearch` | реализовано: `POST /providers/{id}/search` |
| `metadataFetch` | реализовано: ядро вызывает для обложек (`kind:cover`) и текстов (`kind:lyrics`) |
| `importSubmit` + `staging_dir` | реализовано: `POST /import` + staging-пайплайн |
| `scrobble`, `recommend` | реализовано: `/tracks/{id}/scrobble`, `/recommendations` (last.fm-аддон) |
| `notify` | реализовано: ядро рассылает события bridge-аддонам (Listen → `bridge.telegram`) |
| `configure`/config_json | реализовано: конфиг провайдера хранится в БД (`plugins.config_json`), применяется через `configure()`; `GET/PATCH /api/v1/providers/{id}/config` |

**Язык реализации аддона — свободный.** C-линковка нужна только у точки входа (иначе `dlsym`
не найдёт символ); *внутри* аддон — обычный C++23 с модулями: `import mb.plugin;` и
`import std;`. Модуль std собирается из исходников libstdc++ (`bits/std.cc`, поставляется с
GCC ≥ 15; CMake ≥ 4 при GCC 16 делает это автоматически — синтетический std-таргет).
Сборка аддонов — тем же Nix-тулчейном, что и ядро.

Рабочий пример: [server/plugins/examples/mock/](../server/plugins/examples/mock/README.md) —
аддон на `mb.kit` (один класс + точка входа), хост с `dlopen` и декларативные тесты через
харнесс; проверен сборкой на GCC 16.2 (Makefile) и CMake 4.5 (авто-std).

### DX для авторов аддонов

Цель: человек пишет аддон руками, без LLM и без чтения этого документа целиком.

**Что пишет автор** — ровно один класс и три строки входа:

```cpp
import mb.kit;   // даёт и ABI (mb.plugin), и std, и базовый класс

class MyAddon : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.my"; }
    std::string manifest() const override { return R"({ ... })"; }
    std::string metadataSearch(const std::string& q) override {
        if (q.find("metal") == std::string::npos) return {};  // пусто = нет результатов
        log(0, "hit: " + q);
        return R"({"cards":[ ... ]})";
    }
};

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<MyAddon>::vtable();
}
```

**Что за автора делает SDK** (модуль `mb.kit` в `server/plugins/sdk/`):

- `Mb::Bridge` строит vtable и точку входа: исключения, вылетевшие из методов, ловятся и
  превращаются в коды ошибок + лог (границу они не пересекают — правило §4 соблюдено);
- владение памятью `char**` (malloc/free) — целиком за мостом;
- `mb.kit` реэкспортирует `std` — `import std;` автору не нужен;
- помощники `log()/emit()/param()` и конфиг приходят готовыми строками `std::string`.

**Что делает инструментарий** (`server/plugins/mb-addon.sh`):

- `mb-addon new <name>` — генерирует каркас: `src/addon.cpp`, `Makefile` (модули, `std.o` из
  `bits/std.cc`, SDK из `../sdk`), `tests.txt`, README;
- `mb-addon build` / `mb-addon test` — сборка и прогон локальных декларативных тестов через
  харнесс SDK (`sdk/host/mb_harness.cpp`): строки `<op> TAB <args> TAB <ожидаемая подстрока>`.

**Чего автору знать не нужно:** ABI, dlopen, владение памятью, коды ошибок, флаги модулей,
правило std.o. **Нужно знать:** базовый C++, структуру манифеста (§3) и контент-контракты (§6).
Для парсинга JSON внутри аддона SDK будет поставлять `nlohmann/json` (header-only, MIT).

Оценка по факту проверки: `mb-addon new` → `build` → `test` даёт зелёный «привет-мир» за
минуты; дальше автор дописывает только методы своего класса.

## 5. Жизненный цикл и изоляция

- Загрузка: `plugins/*.so`, dlopen, проверка `mbPluginEntry` и `abi`.
- Состояние в БД (таблица `plugins`): enabled/disabled и `config_json` — конфиг провайдера
  (endpoint, ключи и т.п.). Ядро не знает содержимого конфига: оно передаёт строку аддону
  через `configure()` после успешного `init()` при загрузке, при включении
  (`PATCH /providers/{id}`) и сразу при `PATCH /providers/{id}/config`. Горячая
  перезагрузка: SIGHUP или `PATCH /providers/{id}` → переинициализация одного аддона.
- **Ядро живо при падении аддона**: каждый вызов — в try-зоне с сигнальными границами;
  краш аддона → пометка `crashed`, авто-деактивация после N падений, событие в WS.
  Песочница процессами (`runtime: process`, v2) — полная изоляция; TDLib уже так работает.
- Сборка аддонов — тем же Nix-тулчейном, что и ядро (ABI-совместимость гарантируется флейком).
- Dogfooding: первые аддоны (MB/AcoustID/CAA/LRCLIB, Bandcamp, Telegram, last.fm) пишутся
  поверх этого SDK — расширяемость доказана делом.

## 6. Контент-контракты (JSON-схемы, поставляются в SDK)

Стандартизированные типы, которые аддоны **возвращают**, а приложение **рендерит**:

| Контракт | Поля (основные) | Откуда берётся |
|---|---|---|
| `ReleaseCard` | `{id, type: album|single, title, artist, year, cover_url, free: bool, actions[]}` | поиск Bandcamp, рекомендации |
| `TrackListItem` | `{id, title, artist, duration, album_id}` | результаты поиска |
| `MetadataCandidate` | `{id, title, artist, album, year, genre, external_id, source}` | `metadata.lookup` (обогащение библиотеки) |
| `SearchResults` | `{query, cards: [ReleaseCard], tracks: [TrackListItem]}` | `import.source` + `metadata.lookup` |
| `FeedSection` | `{title, style: cards|rows, items: [ReleaseCard]}` | горизонтальная свайп-лента в фиде |
| `RecommendationCard` | `{source, track?, artist?, release?, reason, actions[]}` | `recommend` (last.fm) |
| `HubPage` | `{id, title, cover_url, description, sections: [FeedSection]}` | `hub.provider` (фаза 6) |

`actions[]` — декларативные действия: `import` («забрать»), `play_preview`, `open_url`.
Скачивание по `import` идёт через **общий** конвейер `mb.ingest` (а не кодом аддона в обход ядра);
недостающие метаданные добирает аддон `metadata.*`.

Контракт обогащения — `MetadataCandidate` (`{"results":[...]}`): ядро читает только эти
нормализованные поля, а маппинг специфики провайдера (MusicBrainz `artist-credit`/`releases`)
делает сам аддон. Непрозрачный `external_id` — ключ для `metadata.artwork` (аддон CAA сам
маппирует его в MBID; другой провайдер подставит свой идентификатор).

## 7. Класс bridge (коммуникации наружу)

Музыка не превращается в мессенджер ([federation.md](federation.md)): bridge — это
**уведомления и присутствие**, не чат. Подписка на события `mb.events`:

| Событие | `bridge.telegram` (бот) | `bridge.xmpp` (XEP-0118/0163) |
|---|---|---|
| `now_playing` | сообщение в чат («слушаю X»), команда `/np` | presence с User Tune (XEP-0118) |
| `friend_activity` | «друг Y слушает X» (по настройке) | — |
| `import_complete` | «импорт завершён: N треков» | — |
| `hub_updated` | ссылка на хаб | — |

XMPP-аддон (`org.musicbox.bridge.xmpp`) — минимальный реальный транспорт на сырых
POSIX-сокетах: TCP `host:5222` → XML-стрим → **SASL PLAIN** → новый стрим →
resource bind → `<presence/>` (available) + `<presence><tune>` (XEP-0118) → закрытие
стрима. Креды — из `configure()` (`jid`, `password`, `host`, опционально `port`) или из
`event.credentials.xmpp`; без `jid`/`password` аддон не ходит в сеть, а пишет stanza в
лог ядра (test/mode). STARTTLS **не реализован** (TODO): пароль и присутствие идут
открытым текстом, поэтому допустим только доверенный сервер или localhost/туннель;
публикация через pubsub/PEP (XEP-0163) — тоже TODO. Друзья видят «сейчас слушает» в
своих XMPP-клиентах **без нашего приложения**. Будущее: `bridge.matrix`. Аддон
`import.telegram` (скачивание) — отдельный, к bridge отношения не имеет.

## 8. Discovery-протокол (клиентская часть)

```
GET /api/v1/providers?capability=import
→ {"items": [{id, name, version, capabilities, enabled, status}]}

PATCH /api/v1/providers/{id}  {"enabled": true}   ← персистится в БД, init/shutdown аддона
GET   /api/v1/providers/{id}/config               ← конфиг провайдера из БД ({"config": {...}|null})
PATCH /api/v1/providers/{id}/config  {"config": {...}}  ← сохраняется в БД + configure() аддона
POST  /api/v1/providers/{id}/search  {"query": "..."} ← проксирование в metadataSearch аддона
POST  /api/v1/import {source, params}          ← params соответствуют formSchema
GET  /api/v1/packs                            ← манифесты клиентских паков (после авторизации)
POST /api/v1/packs/{id}/activate
GET /ws?token=...       ← WebSocket-шина событий (live, один поток на сессию):
  {"type":"providers","data":{id, enabled, status, capabilities}}  ← загрузка аддона, enable/disable
  {"type":"job","data":{id, kind, status, progress, error?}}       ← create/running/done/failed
  {"type":"provider.event","data":<jsonEmit аддона>}               ← события аддонов в реальном времени
  {"type":"listen","data":<ActivityPub Listen>}
```

**Реализовано (инкремент 4):** реестр `mb.plugins` — dlopen `plugins/*.so`, разбор манифеста,
`GET /providers` (фильтр `capability`), `PATCH /providers/{id}` (enable/disable с персистом в
SQLite и вызовом `init`/`shutdown`), `POST /providers/{id}/search` — сквозной вызов ABI
(проверено E2E-скриптом [scripts/e2e-plugins.sh](../scripts/e2e-plugins.sh) на mock-аддоне).

**Реализовано (инкремент 6):** `POST /import {source, params}` — создаёт задачу в очереди
(`mb.jobs`), асинхронно вызывает `importSubmit` аддона; `GET /jobs/{id}` и `GET /jobs` —
статус/результат (progress, log, result). Персистентность задач и WS-события — следующие
инкременты; скачивание файлов в staging и `GET /packs` — дальше.

**Реализовано (WS-шина):** `GET /ws` — WebSocket-шина событий `mb.events` (токен в
`?token=`): `job` (create/running/done/failed + рестарт-пометка), `providers` (загрузка
аддона, enable/disable), `provider.event` (вызовы `jsonEmit` аддонов) и `listen`
(ActivityPub Listen). Сообщение — `{"type":"...","data":<json>}`; сессия держит очередь
в одном потоке и шлёт события клиенту. E2E-проба `mb-ws-probe` проверяет доставку
job-события через import.

**Реализовано (инкремент 7):** staging-пайплайн — сервер подставляет `staging_dir` в params
`POST /import`; аддон скачивает/копирует туда файлы; после `importSubmit` сервер сканирует
staging (TagLib) и индексирует в библиотеку, job возвращает `{"imported": N}`. Пример:
[server/plugins/examples/fixtures/](../server/plugins/examples/fixtures/README.md).

**Реализовано (модульность):** конфиги провайдеров вынесены из ядра в аддоны —
`plugins.config_json` в SQLite + `configure()` (при загрузке, включении и через
`PATCH /providers/{id}/config`); `GET /providers/{id}/config` отдаёт сохранённый конфиг.
Ядро знает только capability-имена, провайдерская конфигурация — целиком в аддонах.

Экран «Добавить музыку» в iOS строится динамически: для каждого `import.source` — форма из
`formSchema` (поле «Ссылка Bandcamp», выбор чата Telegram…); результаты — `SearchResults`/
`FeedSection`; настройки аддонов метаданных — экран с приоритетами (перетаскивание) и
конфигами. Новый аддон → `providers.changed` → UI обновлён **без обновления приложения**.

## 9. Референс-аддон: last.fm (scrobble + recommend)

- Авторизация: web-флоу last.fm — iOS открывает браузер, сервер завершает обмен
  (API key → auth token → session key), ключ сессии хранится в конфиге аддона
  (`plugins.config_json`, применяется через `configure()`; при
  мультипользовательности — per-user).
- Скробблинг: события воспроизведения идут из `mbcore` через `POST /tracks/{id}/scrobble`;
  аддон шлёт `track.updateNowPlaying` и `track.scrobble` по правилам last.fm (≥50% трека или
  4 минуты). Офлайн-очередь скробблов — в БД ядра.
- Рекомендации: `track.getSimilar`, `artist.getSimilar`, `user.getRecommendedTracks` →
  `RecommendationCard[]` → экран «Для тебя» + секции «Похожее» на экранах альбома/артиста.
- Цепочка аддонов: у `RecommendationCard` действие `import` — «найти бесплатно на Bandcamp»
  (recommend → import.bandcamp) — демонстрация композиции capability.

## 10. Версионирование и обратная совместимость

- `schema` манифеста и ABI версионируются независимо; ядро поддерживает N-1.
- Контракты — аддитивные: новые поля опциональны; клиенты игнорируют неизвестные.
- Миграция конфигов аддонов — через `configSchema` + сохранение старого JSON при апгрейде.
