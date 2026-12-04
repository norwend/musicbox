# iOS-клиент: SwiftUI-только-UI

> UI — на Swift/SwiftUI; **вся логика — в `mbcore`** ([client-core.md](client-core.md)).
> Дизайн-спецификация — [ui-and-shaders.md](ui-and-shaders.md).

## 1. Структура

Xcode-проект генерируется xcodegen из `ios/project.yml` (сам `.xcodeproj` не коммитим).
Swift-пакеты — только представления/биндинги, без бизнес-логики:

| Пакет | Содержимое |
|---|---|
| `MusicBoxApp` | точка входа, DI, роутинг, таб-бар |
| `MBBindings` | Swift-обёртки над C API `mbcore` (async/await + `@Observable`) |
| `LibraryFeature` | Библиотека (альбомы/артисты/годы/жанры), Альбом, Артист |
| `PlayerFeature` | Сейчас играет, очередь-шит, управление |
| `ProvidersFeature` | «Добавить музыку» (контент-контракты), настройки аддонов |
| `FriendsFeature` | Друзья, активность, плейлисты друзей (фаза 3) |
| `RecommendFeature` | «Для тебя» (last.fm), «Похожее» (фаза 4) |
| `VisualizerFeature` | шейдерные эффекты (GLES-слой, рендерер в `mbcore`), шейдер-паки (фаза 5) |
| `SettingsFeature` | сервер, приватность, квоты, паки, выключатель Funkwhale-интеропа (фаза 7) |

## 2. Аудио-стек

Протокол `PlaybackEngine` в `mbcore` (§3 client-core.md) имеет две реализации:

- **`AVPlayerEngine` (фаза 1)**: `AVQueuePlayer`; стримы ALAC/AAC-MP4 и MP3-original; гаплесс;
  системная интеграция «из коробки»: `MPNowPlayingInfoCenter` (обложка, название, прогресс),
  `MPRemoteCommandCenter` (управление с наушников/локскрина/Динамического острова),
  фоновое аудио (audio background mode), AirPlay.
- **`CustomEngine` (фаза 5)**: AVAudioEngine + AudioToolbox (декодинг PCM вручную) — PCM-тап
  для FFT (шейдеры), кроссфейд, эквалайзер. Вводится **после** стабильного AVPlayerEngine,
  за тем же протоколом; выбор движка — настройка (по умолчанию AVPlayer).

Стрим-заголовки: авторизация через `AVURLAssetHTTPHeaderFieldsKey`; Range-запросы — на стороне
системы, сервер обязан отвечать 206 ([api/openapi.yaml](api/openapi.yaml)).

**Офлайн:** `mbcore` управляет скачиванием (`URLSessionDownloadTask` с resume), квота и выбор
качества — в настройках; локальные FLAC играются нативно (iOS 11+), остальное — в том виде,
в котором скачано (original/alac/aac).

## 3. Экраны (сквозное требование — HIG/Liquid Glass, см. [ui-and-shaders.md](ui-and-shaders.md))

Библиотека · Альбом · Артист · Поиск (`.searchable` + подсказки) · Сейчас играет · Добавить
музыку · Плейлисты · Для тебя · Друзья (ф.3) · Хабы (ф.6) · Настройки.

## 4. Доступность и локализация

Dynamic Type (все размеры), VoiceOver-лейблы, `reduceMotion` (шейдеры отключаются),
Low Power Mode (статичный фон), тёмная/светлая темы — системные. Локализация: ru/en
(String Catalogs), контентные строки из контрактов аддонов — на языке сервера.

## 5. Сборка и CI **без Mac**

Разработка идёт на Linux: `mbcore` собирается/тестируется локально. SwiftUI-код пишется в
редакторе, компилируется и проверяется в CI (локально Xcode не нужен; превью SwiftUI
недоступны — компенсируется снапшот-тестами и прогоном на устройстве).

| Джоба | Раннер | Что делает |
|---|---|---|
| `mbcore-linux` | ubuntu-latest | сборка (обе ветки: модули/заголовки) + тесты + sanitizers |
| `ios-build` | macOS-15 (Xcode) | сборка `mbcore` под iOS, `xcodebuild build` + тесты в симуляторе + snapshot-тесты, unsigned `.ipa` артефактом |

Установка на устройство: платный Apple Developer ($99/год) → TestFlight; бесплатно — личный
аккаунт + **AltStore/SideStore** (самоподпись, 7 дней с автообновлением; приложение этому не
мешает). Минуты: публичный репозиторий — бесплатные macOS-минуты GitHub Actions; частный —
лимит меньше, запасной вариант Codemagic/Bitrise. Workflow: `infra/.github/workflows/ios.yml`.

## 6. Тестирование UI

Swift Testing (модели-биндинги, моки на уровне C API через URLProtocol-аналоги), snapshot-тесты
экранов (в CI), аудит доступности (Accessibility Inspector в прогонах), perf-тест шейдеров
(60 fps, GLES-тайминги) — см. [ui-and-shaders.md](ui-and-shaders.md) §5.
