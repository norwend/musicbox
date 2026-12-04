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
| `hub.provider` | внешние источники подборок/хабов | (фаза 6+) |

Класс **bridge** (§7) слушает события шины `mb.events` и доставляет их во внешние системы;
музыку не скачивает и в ядро не входит.

## 3. Манифест аддона

Экспортируется аддоном (`mb_plugin_v1.manifest()`), JSON:

```json
{
  "schema": 1,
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

## 4. ABI v1 (C-интерфейс)

Граница — чистый C (`extern "C"`): через неё **не ходят** STL-типы, исключения, std::string.
Версия ABI в имени структуры; мажорная несовместимость → новый `mb_plugin_v2` + `abi` в манифесте.

```c
/* mb_plugin.h (SDK, поставляется ядром) */
#define MB_PLUGIN_ABI 1

typedef struct mb_ctx mb_ctx;              /* непрозрачный контекст ядра */

typedef struct {
    int      (*http_get)(mb_ctx*, const char* url, const char* user_agent,
                         char** body, size_t* body_len, int* status, char** err);
    void     (*log)(mb_ctx*, int level, const char* msg);
    void     (*emit)(mb_ctx*, const char* event, const char* json_payload); /* mb.events */
    void*    user_data;
} mb_ctx_v1;

typedef struct {
    const char* (*manifest_json)(void);          /* манифест §3 */
    int         (*init)(mb_ctx_v1* ctx);        /* 0 = ok, иначе код ошибки */
    int         (*configure)(mb_ctx_v1* ctx, const char* json); /* конфиг из БД */
    void        (*shutdown)(mb_ctx_v1* ctx);
    /* операции по capabilities — таблица колбэков: */
    struct {
        int (*import_submit)(mb_ctx_v1*, const char* params_json,
                             const char* staging_dir, char** job_json, char** err);
        int (*metadata_search)(mb_ctx_v1*, const char* query_json, char** results_json, char** err);
        int (*metadata_fetch)(mb_ctx_v1*, const char* mbids_json, char** results_json, char** err);
        int (*scrobble)(mb_ctx_v1*, const char* event_json, char** err);
        int (*recommend)(mb_ctx_v1*, const char* query_json, char** cards_json, char** err);
    } ops;
} mb_plugin_v1;

/* экспорт из .so: */
MB_PLUGIN_EXPORT const mb_plugin_v1* mb_plugin_entry(void);
```

Правила: вся память — через функции SDK (`mb_alloc`/`mb_free`) или передача владения, описанная в
SDK; ошибки — коды + `err`-строки (никаких исключений через границу); колбэки — без блокировок
дольше сетевого таймаута (иначе аддон считается зависшим: ядро шлёт отдельный watchdog).

**Язык реализации аддона — свободный.** Граница остаётся `extern "C"` (у C++ нет стабильного
ABI, а у модулей — ABI-истории через границы shared-библиотек), но *внутри* аддон может быть
на **C++23 с модулями**: SDK поставляет C-заголовок и модульную обёртку `import mb.plugin;`
(фасад над заголовком, как в [ADR-0010](decisions/0010-client-core-cpp.md)); доступен и
`import std;` на тулчейне сервера ([ADR-0001](decisions/0001-cpp23-modules.md)). Сборка аддонов —
тем же Nix-тулчейном, что и ядро.

Рабочий пример: [server/plugins/examples/mock/](../server/plugins/examples/mock/README.md) —
C-ABI заголовок, модульный фасад, аддон с `import` и хост с `dlopen`; проверен сборкой на
GCC 16.2 и CMake 4.5.

## 5. Жизненный цикл и изоляция

- Загрузка: `plugins/*.so`, dlopen, проверка `mb_plugin_entry` и `abi`.
- Состояние в БД (`plugins`, `plugin_config`): enabled/disabled, конфиг JSON. Горячая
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
| `SearchResults` | `{query, cards: [ReleaseCard], tracks: [TrackListItem]}` | `import.source` + `metadata.lookup` |
| `FeedSection` | `{title, style: cards|rows, items: [ReleaseCard]}` | горизонтальная свайп-лента в фиде |
| `RecommendationCard` | `{source, track?, artist?, release?, reason, actions[]}` | `recommend` (last.fm) |
| `HubPage` | `{id, title, cover_url, description, sections: [FeedSection]}` | `hub.provider` (фаза 6) |

`actions[]` — декларативные действия: `import` («забрать»), `play_preview`, `open_url`.
Скачивание по `import` идёт через **общий** конвейер `mb.ingest` (а не кодом аддона в обход ядра);
недостающие метаданные добирает аддон `metadata.*`.

## 7. Класс bridge (коммуникации наружу)

Музыка не превращается в мессенджер ([federation.md](federation.md)): bridge — это
**уведомления и присутствие**, не чат. Подписка на события `mb.events`:

| Событие | `bridge.telegram` (бот) | `bridge.xmpp` (XEP-0118/0163) |
|---|---|---|
| `now_playing` | сообщение в чат («слушаю X»), команда `/np` | публикация User Tune (pubsub) |
| `friend_activity` | «друг Y слушает X» (по настройке) | — |
| `import_complete` | «импорт завершён: N треков» | — |
| `hub_updated` | ссылка на хаб | — |

XMPP: лёгкий встроенный клиент или Prosody-компонент — решение при реализации (ADR-0005
ссылается); друзья видят «сейчас слушает» в своих XMPP-клиентах **без нашего приложения**.
Будущее: `bridge.matrix`. Аддон `import.telegram` (скачивание) — отдельный, к bridge отношения не имеет.

## 8. Discovery-протокол (клиентская часть)

```
GET /api/v1/providers?capability=import
→ [{id, name, capabilities, formSchema, config, enabled, status}]

POST /api/v1/import {source, params}          ← params соответствуют formSchema
GET  /api/v1/packs                            ← манифесты клиентских паков (после авторизации)
POST /api/v1/packs/{id}/activate
WS: providers.changed, pack.updated
```

Экран «Добавить музыку» в iOS строится динамически: для каждого `import.source` — форма из
`formSchema` (поле «Ссылка Bandcamp», выбор чата Telegram…); результаты — `SearchResults`/
`FeedSection`; настройки аддонов метаданных — экран с приоритетами (перетаскивание) и
конфигами. Новый аддон → `providers.changed` → UI обновлён **без обновления приложения**.

## 9. Референс-аддон: last.fm (scrobble + recommend)

- Авторизация: web-флоу last.fm — iOS открывает браузер, сервер завершает обмен
  (API key → auth token → session key), ключ сессии хранится в `plugin_config` (при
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
