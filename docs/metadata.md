# Метаданные: обогащение из интернета

> Реализуется **аддонами** класса `metadata.*` поверх аддон-SDK ([addons.md](addons.md)); ядро
> (ядро) содержит только конвейер: очередь задач, приоритеты, слияние результатов;
> сами источники — аддоны `metadata.lookup` / `metadata.artwork` / `metadata.lyrics`.

## 1. Приоритет источников

Конвейер для трека без полных тегов (в порядке убывания доверия):

| # | Источник | Аддон (capability) | Когда применяется |
|---|---|---|---|
| 1 | Встроенные теги | ядро (TagLib) | всегда; приоритет над сетью |
| 2 | MBID из тегов → MusicBrainz | `metadata.lookup` (musicbrainz) | есть MBID |
| 3 | Акустический отпечаток → AcoustID → MBID | `metadata.fingerprint` (chromaprint) | тегов нет/ненадёжны |
| 4 | Текстовый поиск: MusicBrainz → Deezer/iTunes (резерв) | `metadata.lookup` | есть имя файла/минимум тегов |
| 5 | Ручное сопоставление пользователем | UI + `POST /tracks/{id}/enrich` | всё остальное не сработало |

Правила: встроенные теги **всегда выигрывают** у сетевых; сетевые результаты требуют
подтверждения, если расходятся с тегами более чем по артисту/названию (порог схожести — edit
distance ≥ 0.85 по нормализованным строкам). Все внешние результаты кэшируются по MBID.

## 2. Внешние сервисы и лимиты

| Сервис | Что берём | Лимиты (обязательны) |
|---|---|---|
| [MusicBrainz API](https://musicbrainz.org/doc/MusicBrainz_API) | recording/release/artist, артист-кредиты, годы, жанры | **1 rps**, честный User-Agent, кэш MBID в БД |
| [AcoustID](https://acoustid.org/webservice) | fingerprint → MBID (chromaprint/fpcalc) | **3 rps, некоммерческое использование** |
| [Cover Art Archive](https://musicbrainz.org/doc/Cover_Art_Archive/API) | обложки релизов (Front, 500/1200px) | как MusicBrainz; кэш в `data/art/` |
| [LRCLIB](https://lrclib.net/docs) | тексты: обычные + синхронизированные (LRC) | штатные рейт-лимиты, без ключа |
| Deezer / iTunes Search | резервный текстовый поиск | опциональные аддоны |

Дросселирование — в ядре (очередь/ретраи) и в самих провайдерах: глобальные и per-provider лимиты, экспоненциальный backoff,
ретраи, отложенные задачи при 429/503. Политика конфигурируется.

## 3. Пайплайн задачи обогащения

```
задача (track.enrich) → оценка полноты тегов → при неполноте:
  fingerprint(если нет MBID) → acoustid → MBID → MusicBrainz lookup → слияние →
  обложка (CAA по release-id, иначе embedded) → тексты (LRCLIB по artist/track/album/duration) →
  запись в БД → WS track.enriched
```

Слияние записывает `metadata_source` на каждом поле (tags|musicbrainz|acoustid|manual) — это
позволяет показывать происхождение в UI и откатывать ручные правки.

## 4. Массовое авто-обогащение (auto-tags)

Ручной `POST /api/v1/tracks/{id}/enrich` обогащает один трек и только возвращает кандидатов.
Для наполнения библиотеки есть фоновый job:

```
POST /api/v1/library/enrich
Authorization: Bearer <token>
Content-Type: application/json

{"apply":"tags","scope":"missing","limit":50}
```

Тело опционально (все поля необязательны). Ответ — `202 Accepted`:

```json
{"id":"job-42","status":"queued","kind":"enrich"}
```

Дальше прогресс и результат — существующим `GET /api/v1/jobs/{id}` (job персистентен в
SQLite, статусы `queued|running|done|failed`, `progress` 0..100) и через WebSocket-шину
(`{"type":"job",...}` на каждом шаге прогресса).

| Поле | Значения | По умолчанию | Смысл |
|---|---|---|---|
| `apply` | `tags` \| `covers` \| `lyrics` \| `all` | `tags` | что применять |
| `scope` | `missing` \| `all` | `missing` | какие треки брать |
| `limit` | 1..500 (клампится) | 50 | максимум треков в job'е |

Политика `scope`:

- **`missing`** — только треки без исполнителя/альбома. «Пусто» — это пустая строка **или**
  служебные маркеры сканера `Unknown Artist` / `Unknown Album`; треки с реальными тегами
  не трогаются. Найденные значения заполняют только пустые/служебные поля, существующие
  переживают повторное обогащение.
- **`all`** — все треки (в порядке `tracks.id`, не более `limit`); непустые поля
  перезаписываются найденными. Пустые значения от провайдера не стирают данные.

Что делает `apply`:

- **`tags`** — `metadata.lookup`-провайдеры (musicbrainz и т.п.): запрос `"artist title"`,
  а если исполнитель неизвестен — имя файла без ведущего номера трека (`01 - foo.flac` →
  `foo`). Берётся первый пригодный кандидат первого ответившего провайдера (нормализованный
  контракт `{"results":[...]}` — `MetadataCandidate`), поля `title/artist/album/year/genre`.
  Запись в БД: `tracks.title`, `tracks.artist_id`, а
  альбомные `albums.title/artist_id/year/genre` — в существующую строку альбома (id не
  меняется, чтобы не рассыпать альбом на копии).
- **`covers`** — для альбомов **без** обложки: непрозрачный `external_id` из того же
  lookup-кандидата → `metadata.artwork` (CAA) → скачивание в `data/art/<album_id>.jpg` →
  `albums.cover_path`.
  Существующие обложки не перезаписываются (независимо от `scope`).
- **`lyrics`** — `metadata.lyrics` (LRCLIB): текст и synced-LRC кэшируются в таблицу
  `track_lyrics`; `GET /api/v1/tracks/{id}/lyrics` сначала читает кэш и только потом идёт
  к провайдеру.
- **`all`** — всё перечисленное.

`result` job'а: `kind/apply/scope/tracks/updated/skipped/failed/covers/lyrics` и `items` —
список `{"track_id","fields":["title","artist",...]}` только по реально изменённым трекам.
Ошибки отдельных провайдеров и треков не фатальны: пишутся в `log` job'а, остальные треки
продолжают обрабатываться. Job синхронный и последовательный (по одному треку, свой
поток на задачу); глобальные рейт-лимиты MusicBrainz 1 rps задаёт `limit` — большие
значения растягивают job по времени.

Примеры:

```sh
# дозаполнить пустые теги у 50 треков
curl -X POST -H "Authorization: Bearer musicbox-dev" \
     -H 'Content-Type: application/json' -d '{}' \
     http://127.0.0.1:18080/api/v1/library/enrich

# перезаписать теги и забрать обложки у всех треков (до 500)
curl -X POST -H "Authorization: Bearer musicbox-dev" \
     -H 'Content-Type: application/json' \
     -d '{"apply":"all","scope":"all","limit":500}' \
     http://127.0.0.1:18080/api/v1/library/enrich
```

## 5. Ручное сопоставление (UI)

1. Экран трека/альбома → «Подобрать метаданные» → `POST /tracks/{id}/enrich` (или по альбому).
2. Сервер возвращает кандидатов (ReleaseCard-подобный список с оценкой совпадения).
3. Пользователь выбирает → `PATCH /tracks/{id}/metadata` (поля: title, artists, album, year,
   genre, mbids, artwork_url) → переиндексация → `library.updated`.
4. Любая ручная правка помечает поле `source: manual` и переживает повторные обогащения.

## 6. Карта ошибок

| Ситуация | Поведение |
|---|---|
| Нет совпадений | трек остаётся в «Неизвестный исполнитель», `needs_enrich` |
| Ложное совпадение (низкая схожесть) | кандидаты только в UI, авто-применение запрещено |
| Рейт-лимиты/сеть | задача переоткладывается с backoff, не блокирует библиотеку |
| Несколько релизов одного трека | выбирается по album/год/порядку диска; конфликт — в UI |
| Обложки нет в CAA | embedded-обложка, иначе заглушка; возможность загрузить свою |
