[![Certified AI Slop Pro Max](https://narusenia.github.io/ai-slop-badge/badges/ai-slop-deluxe.svg)](https://narusenia.github.io/ai-slop-badge/)

[![WARN-LLM GENERATED](https://img.shields.io/badge/WARN-LLM%20GENERATED-FF6347)](https://github.com/40ants/ai-badges)

# BEWARE: AI SLOP AHEAD

# MusicBox

Персональный музыкальный стриминг-сервер с федерацией: ваша музыка стримится на iPhone
(Range-стриминг FLAC/MP3/…), метаданные, обложки и тексты подтягиваются из интернета через
подключаемые аддоны, друзья со своими серверами объединяются через ActivityPub
(Funkwhale-совместимое подмножество). Сервер — C++23 с модулями, общая логика клиентов —
C++-ядро `mbcore` (C-API), UI — нативный SwiftUI (iOS 26+).

> Статус: **фазы 1–4 в активной работе** — стриминг-ядро, аддон-экосистема и протокольное
> ядро федерации реализованы и покрыты тестами; точный список сделанного и пробелов —
> в [docs/roadmap.md](docs/roadmap.md#статус-реализации).

## Что уже работает

- **Стриминг**: сканирование «хаотичной» библиотеки (FLAC/MP3/WAV/OGG/Opus/M4A/AAC, TagLib),
  SQLite-индекс, REST API, потоковая отдача с `Range`/206, `ETag`/`If-Range` — проверяется
  бит-в-бит (sha256 полного стрима и диапазонов в E2E);
- **Загрузка**: `POST /api/v1/upload` (multipart) и импорт из аддонов через staging;
- **Метаданные — аддоны** (ядро провайдеров не знает): `musicbrainz`, `coverart` (CAA),
  `lrclib` (синхро-тексты), `lastfm` (scrobble с подписью + рекомендации), `urlimport`
  (прямые ссылки), `bridge.telegram` (уведомления о «сейчас играет»);
- **Федерация**: WebFinger, ActivityPub Actor, NodeInfo 2.1, RSA-2048 + HTTP Signatures,
  inbox/outbox, Follow/Accept/Undo, Listen/Like, allowlist, блок-лист, персистентная очередь
  доставки с бэкоффом — проверяется тестом **двух живых инстансов**;
- **Клиент**: C++-ядро `mbcore` (модели/API/очередь, POSIX-транспорт) + C-API + SwiftUI-каркас
  (библиотека → альбом → плеер с буферизацией 15 с и обложками).

## Быстрый старт (Nix, Linux)

```sh
git clone https://github.com/norwend/musicbox.git && cd musicbox

# сборка сервера и клиентского ядра
nix develop path:$PWD/infra#server -c bash -c \
  'cmake -S server -B build/server -G Ninja && cmake --build build/server'

# тестовые фикстуры и запуск
nix develop path:$PWD/infra#server -c bash -c 'scripts/make-fixtures.sh'
nix develop path:$PWD/infra#server -c bash -c \
  './build/server/musicbox-server --library tests/fixtures/music --data data/server --port 18080'

# проверка
curl http://127.0.0.1:18080/api/v1/healthz   # {"status":"ok","version":...}
curl -r 0-99 http://127.0.0.1:18080/api/v1/tracks/1/stream -o part.bin   # 206, 100 байт
```

В песочницах с переопределёнными XDG-каталогами добавьте:
`export XDG_CACHE_HOME=$PWD/.nixcache XDG_STATE_HOME=$PWD/.nixstate XDG_CONFIG_HOME=$PWD/.nixconfig`.
Все опции — `--help` или [server/README.md](server/README.md).

## Тесты

```sh
nix develop path:$PWD/infra#server -c bash -c \
  'ctest --test-dir build/server --output-on-failure && ctest --test-dir build/core --output-on-failure'
nix develop path:$PWD/infra#server -c bash -c 'scripts/e2e-plugins.sh'   # → PLUGINS E2E OK
```

E2E поднимает локальные stub-сервисы (MusicBrainz/CAA/LRCLIB/last.fm/Telegram) и проверяет
весь конвейер: аддоны → импорт → обогащение → обложки → тексты → скробблинг → мост → два
федеративных инстанса. То же самое гоняет CI ([.github/workflows/ci.yml](.github/workflows/ci.yml)),
плюс интеграцию mbcore против живого сервера.

## Компоненты

| Компонент | Стек | Описание |
|---|---|---|
| [`server/`](server/README.md) | C++23 (модули `mb.*`), Boost.Beast, SQLite, TagLib, OpenSSL | библиотека, REST, стриминг, реестр аддонов, федерация |
| [`server/plugins/sdk`](docs/addons.md) | ABI v3 (`mb.plugin`) + `mb.kit` | SDK аддонов: `import mb.kit;` и класс — всё остальное скрыто |
| [`server/plugins/examples`](docs/addons.md#3a-готовые-аддоны-в-репозитории) | C++23 | 8 аддонов: musicbrainz, coverart, lrclib, lastfm, urlimport, bridge.telegram + демо mock/fixtures |
| [`core/`](core/README.md) | C++23, мост C-API | `mbcore`: модели, API, очередь, транспорт (POSIX; iOS — URLSession позже) |
| [`ios/`](ios/README.md) | Swift 6, SwiftUI, iOS 26+ | UI-каркас: библиотека/альбом/плеер (сборка — macOS-CI) |
| [`infra/flake.nix`](infra/flake.nix) | Nix | воспроизводимый тулчейн (GCC 16, CMake, OpenSSL, ffmpeg…) |
| [`docs/`](docs/roadmap.md) | — | архитектура, роадмап, ADR, OpenAPI |

## Документация

[architecture.md](docs/architecture.md) · [roadmap.md](docs/roadmap.md) (фазы 0–7, статус) ·
[addons.md](docs/addons.md) · [federation.md](docs/federation.md) · [metadata.md](docs/metadata.md) ·
[ingestion.md](docs/ingestion.md) · [client-core.md](docs/client-core.md) · [ios.md](docs/ios.md) ·
[ui-and-shaders.md](docs/ui-and-shaders.md) · [dsl.md](docs/dsl.md) ·
[api/openapi.yaml](docs/api/openapi.yaml) · [decisions/](docs/decisions/) (ADR 0000–0011)

## iOS

SwiftUI-каркас готов; сборка — в GitHub Actions (macOS), включается переменной
`ENABLE_IOS_CI=true` (Settings → Actions → Variables): xcodegen → xcodebuild → unsigned
`.ipa`-артефакт (установка на телефон — самоподпись AltStore/SideStore, см. [docs/ios.md](docs/ios.md)).
Подробный план доводки до «рабочего» приложения — в [docs/roadmap.md](docs/roadmap.md#статус-реализации).

## Лицензия

[MIT](LICENSE) © 2026 MusicBox contributors
