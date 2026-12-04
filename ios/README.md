# iOS-клиент MusicBox

SwiftUI-приложение поверх C++-ядра [`mbcore`](../core/README.md): UI — только слой
отображения, бизнес-логика — в C++ (через C-API `core/include/mbcore/capi.h`).

## Состав

| Путь | Роль |
|---|---|
| `project.yml` | xcodegen-спека (iOS 18+, Swift 6, strict concurrency; Liquid Glass 26+ через `if #available`) |
| `MusicBox/Bridge/MbcoreC.h` | bridging header: `#include "mbcore/capi.h"` |
| `MusicBox/Net/MBCore.swift` | обёртка C-API: JSON → Codable, ошибки |
| `MusicBox/Models/Models.swift` | `Album/Track/Artist/AlbumDetail` (зеркало API) |
| `MusicBox/App/MusicBoxApp.swift` | точка входа + `AppModel` (сервер, токен, альбомы) |
| `MusicBox/Features/*.swift` | LibraryView, AlbumView, PlayerView (AVPlayer + Range) |

Сервер задаётся в `UserDefaults` ключами `serverBaseURL`/`serverToken` (по умолчанию —
`http://127.0.0.1:18080` и `musicbox-dev`; для устройства — LAN-адрес сервера).

## Сборка (macOS)

```sh
# 1. статическая библиотека mbcore под iOS (arm64, iOS 18; для симулятора добавьте -DCMAKE_OSX_SYSROOT=iphonesimulator)
cmake -S core -B build/mbcore-ios -G Xcode \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=18.0 -DNLOHMANN_INCLUDE_DIR="$(brew --prefix nlohmann-json)/include"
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

- Плеер — минимальный AVPlayer (без очереди/кроссфейда; очередь живёт в `mbcore::Queue`).
- Liquid Glass/Liquid-эффекты и шейдеры — следующая итерация ([docs/ui-and-shaders.md](../docs/ui-and-shaders.md)).
- Дизайн-спецификация экранов — [docs/ios.md](../docs/ios.md).
