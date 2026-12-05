# iOS-клиент MusicBox

SwiftUI-приложение поверх C++-ядра [`mbcore`](../core/README.md): UI — только слой
отображения, бизнес-логика — в C++ (через C-API `core/include/mbcore/capi.h`).

## Состав

| Путь | Роль |
|---|---|
| `project.yml` | xcodegen-спека (iOS 26+, Swift 6, strict concurrency) |
| `MusicBox/Bridge/MbcoreC.h` | bridging header: `#include "mbcore/capi.h"` |
| `MusicBox/Net/MBCore.swift` | обёртка C-API: JSON → Codable, ошибки |
| `MusicBox/Models/Models.swift` | `Album/Track/Artist/AlbumDetail` (зеркало API) |
| `MusicBox/App/MusicBoxApp.swift` | точка входа + `AppModel` (сервер, токен, альбомы) |
| `MusicBox/Features/*.swift` | LibraryView, AlbumView, PlayerView (AVPlayer + Range) |

Сервер задаётся адресом `serverBaseURL` в `UserDefaults` и токеном `serverToken` в
**Keychain** (по умолчанию — `http://127.0.0.1:18080` и `musicbox-dev`; для устройства —
LAN-адрес сервера).

## Сборка (macOS)

```sh
# 1. статическая библиотека mbcore под iOS (arm64, iOS 26; для симулятора добавьте -DCMAKE_OSX_SYSROOT=iphonesimulator)
cmake -S core -B build/mbcore-ios -G Xcode \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=26.0 -DNLOHMANN_INCLUDE_DIR="$(brew --prefix nlohmann-json)/include"
cmake --build build/mbcore-ios --config Release

# 2. Xcode-проект из спеки
xcodegen generate --spec ios/project.yml --project ios

# 3. сборка (симулятор или устройство)
xcodebuild -project ios/MusicBox.xcodeproj -scheme MusicBox \
  -destination 'platform=iOS Simulator,name=iPhone 17' build
```

Зависимости: Xcode 26+, `xcodegen`, `cmake`, `nlohmann-json` (brew), `ffmpeg` — только для
генерации тестовых файлов на стороне сервера.

## CI

Linux-джобы (сборка сервера, юнит- и интеграционные тесты mbcore) — всегда.
macOS-джоба (xcodegen + xcodebuild) включается переменной репозитория `ENABLE_IOS_CI=true`
(см. `.github/workflows/ci.yml`).

## Ограничения текущего каркаса

Реализовано (см. `docs/audit/report.md` §5 §ui): библиотека/альбом/артист/поиск, плеер с
обложкой/прогрессом/Now Playing/scrobble, избранное через кэш mbcore, обложки через дисковый
кэш mbcore, Keychain-токен, локализация ru/en. Ниже — осознанные дельты, ждущие C-API в
`mbcore`/сервере (вне `ios/`):

- **Очередь / up-next / автопереход.** В `mbcore` есть `mbcore::Queue`, но в C-API не
  экспортированы `next`/`previous`; шит очереди показывает только «сейчас играет», автоперехода
  нет. Нужно: C-API очереди в `core/`.
- **Синхронные тексты (LRC).** Сервер отдаёт `/api/v1/tracks/{id}/lyrics` (`plain`/`synced`),
  но в mbcore нет C-API текстов; плеер их не показывает. Нужно: `mbcoreLyrics` в `core/`.
- **Настройки: квоты/приватность/паки.** Серверные эндпоинты `/api/v1/packs`,
  `/api/v1/federation/quotas` и `/api/v1/profile` существуют, но mbcore экспонирует только
  профиль. Нужно: C-API `mbcorePacks`/`mbcoreQuotas` (+приватность) в `core/`.
- **Форма конфигурации аддона (`formSchema`).** Сервер пока не отдаёт `formSchema` (задача
  ядра C22/t12); экран «Аддоны» ограничен вкл/выкл + статус/версия/возможности.

- Дизайн-спецификация экранов — [docs/ios.md](../docs/ios.md), правила стекла —
  [docs/ui-and-shaders.md](../docs/ui-and-shaders.md).
