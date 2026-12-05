# Аудит iOS-интерфейса: HIG / Liquid Glass, чистота, консистентность

- Дата: 2026-12-05
- Исполнитель: `ui-auditor` (задача `t4`)
- Метод: статический аудит Swift-кода `ios/MusicBox/` (локально Xcode нет — компиляция не прогонялась)
- Эталоны: `docs/ios.md` (§1 «Swift — только UI», §3 экраны, §4 доступность/локализация),
  `docs/ui-and-shaders.md` (§1 базовые факты, §2 правила Liquid Glass, §3 сводка экранов),
  `docs/client-core.md` §1 (граница «логика в `mbcore`»).

## Рамка аудита (зафиксирована)

По уточнению пользователя, экраны **прослушивания — часть основной функциональности**
(«надо же музыку слушать»), поэтому они аудируются и входят в ТЗ фиксов наравне с экранами
управления библиотекой/сервером. К ним относятся: `PlayerView`, мини-плеер, Now Playing,
очередь, элементы управления воспроизведением.

**Вне аудита/полировки** (feature-freeze как реальные «экстра»): шейдеры/CustomEngine/
FFT/EQ (фаза 5), HLS-лесенка, Funkwhale-интероп, хабы/DSL/Android (фазы 6–7). Их отсутствие
или неготовность ниже отмечается как «фаза N», но ТЗ полировки для них не выписывается.

## Итоговая сводка

| Severity | Кол-во | Комментарий |
|---|---|---|
| 🔴 Критично | 1 | data-race на непотокобезопасном C-клиенте |
| 🟠 Высокий | 14 | бизнес-логика в Swift, токен в UserDefaults, отсутствие ключевых экранов/состояний, несоответствие плеера спеке |
| 🟡 Средний | 20 | пустые/загрузочные/ошибочные состояния, доступность, форматирование |
| ⚪ Низкий | 11 | полировка, анти-паттерны, мелочи |

Главный вывод: каркас чистый и модульный по границам файлов, но (1) нарушается базовый
принцип «Swift — только UI» в слое `AppModel`/`ImportView`/`RemoteArtwork`; (2) Liquid Glass
применён ровно в одном месте (мини-плеер), остальные экраны — «голый» SwiftUI без системных
материалов, параллакса и вибрации; (3) отсутствует ряд экранов из `ios.md` §3.

---

## 1. Принцип «Swift — только UI» — нарушения

> `ios.md` §1 и `client-core.md` §1: в Swift — только представления/биндинги; сеть, кэш,
> очередь, избранное (локальный кэш + синк), офлайн, ключи — в `mbcore`.

### 🔴 V1. Data-race на непотокобезопасном `CoreClient`
- Файл: `ios/MusicBox/App/MusicBoxApp.swift` (все `load*`/`toggle*` через `Task.detached`),
  `ios/MusicBox/Net/MBCore.swift` (`CoreClient` держит `OpaquePointer?` handle).
- `capi.h` (стр. 6): «клиент не является потокобезопасным — один поток на клиент». Но каждый
  вызов оборачивается в `Task.detached { try client.… }`, а `Task.detached` исполняется на
  глобальном конкурентном исполнителе — разные вызовы (например, `loadAlbums` + `loadFavorites`
  в `LibraryView`) могут войти в один и тот же `handle` параллельно из разных потоков.
- ТЗ: сериализовать обращения — сделать `CoreClient` актором/серийной очередью, либо
  гарантировать «один клиент = один поток» на стороне Swift, либо (лучше) задокументировать
  и реализовать потокобезопасность в `mbcore`. Заодно `@unchecked Sendable` заменить на
  реально проверяемую модель конкурентности.

### 🟠 V2. Избранное: локальный кэш и синхронизация реализованы в Swift
- Файл: `ios/MusicBox/App/MusicBoxApp.swift` (`favTracks/favAlbums/favPlaylists`,
  `isFavorite(kind:id:)`, `toggleFavorite(kind:id:)` с деревом решений append/remove/resync).
- По `client-core.md` §1 «избранное/плейлисты (локальный кэш + синк с сервером)» — внутри
  `mbcore`. Сейчас логика определения «on», маппинг kind→локальный список, досинхронизация
  при отсутствии объекта — в Swift.
- ТЗ: вынести состояние избранного и оптимистичные переключения в `mbcore`
  (новый C-API: cached favorites + optimistic toggle с откатом), Swift оставить только
  `@Observable`-биндинг.

### 🟠 V3. Рекомендации: выбор seed-трека — в Swift
- Файл: `ios/MusicBox/App/MusicBoxApp.swift` → `loadRecommendations()` (строки 193–208):
  «если треки пусты — загрузи, затем возьми `tracks[0]`».
- Выбор первого трека библиотеки как seed — бизнес-правило, а не UI.
- ТЗ: перенести выбор seed в `mbcore` (или серверный эндпоинт «рекомендации для библиотеки»),
  Swift лишь отображает результат.

### 🟠 V4. Обложки качает и «кэширует» Swift (без дискового кэша)
- Файл: `ios/MusicBox/Features/RemoteArtwork.swift` — прямой `URLSession.shared.data(for:)`
  с ручным Bearer-заголовком; кэш — только `@State private var image` (на время жизни view).
- По `client-core.md` §1 «кэш обложек на диске» — ответственность `mbcore`. Текущая реализация
  перекачивает обложку при каждом скролле/возврате, молча показывает заглушку при 401,
  не имеет retry/кэша.
- ТЗ: добавить в `mbcore` API обложки (фетч + дисковый кэш + авторизация), в Swift — только
  `Image(uiImage:)` по URL/идентификатору. Абсолютные `cover_url` должен отдавать `mbcore`
  (см. V5), тогда Bearer-ручное шитьё заголовка исчезает.

### 🟠 V5. Резолв относительных путей обложек — в Swift
- Файл: `ios/MusicBox/App/MusicBoxApp.swift` → `artworkURL(for:)` (строки 55–58).
- Сборка `URL(string: path, relativeTo: URL(string: baseURL))` — сетевая/транспортная забота,
  должна быть в `mbcore` (которому `baseURL` уже передан).
- ТЗ: `mbcore` возвращает готовые абсолютные URL в DTO; `artworkURL` удалить.

### 🟠 V6. Креденшелы и флаг онбординга — в `UserDefaults`, не в Keychain
- Файлы: `ios/MusicBox/App/MusicBoxApp.swift` (строки 6–7, 22–25), `RootView.swift` (стр. 9),
  `ConnectionView.swift` (стр. 53).
- `serverToken` хранится в `UserDefaults` открытым текстом (синхронизируется в iCloud),
  `serverSetupDone` — тоже. `client-core.md` §1: «ключи/креденшелы — Keychain (iOS) через
  callback-интерфейс».
- ТЗ: токен — в Keychain; флаг онбординга — в состоянии `AppModel` (а не в `UserDefaults`
  из `@State`-инициализатора и из вью).

### 🟠 V7. Оркестрация импорта — в View
- Файл: `ios/MusicBox/Features/ImportView.swift` → `upload(url:item:)` (строки 82–114):
  цикл `for _ in 0..<30 { try await Task.sleep … }` + интерпретация статусов задачи.
- Поллинг задачи/таймаут — бизнес-логика импорта, не UI.
- ТЗ: перенести в `mbcore` (job-wait с таймаутом/отменой) либо как минимум в `AppModel`;
  View оставить рендер очереди и прогресса.

### 🟠 V8. Чтение файла целиком на main-потоке
- Файл: `ios/MusicBox/Features/ImportView.swift` → `Data(contentsOf: url)` (стр. 88).
- Синхронное чтение всего аудиофайла (сервер принимает до 512 МБ) блокирует main-актор
  и держит файл в памяти.
- ТЗ: читать в фоне (`Task.detached`/потоково) или передавать `mbcore` путь/поток вместо
  полного буфера.

---

## 2. Глобальные нарушения HIG / Liquid Glass / доступности / локализации

### 🟠 G1. Liquid Glass применён только на мини-плеере
- Единственное использование — `MiniPlayerView` (`.glassEffect(.regular, in: .capsule)`).
  Хедеры альбома/плеера, кнопки плеера, шиты, таб-бар-акценты не используют системные
  материалы; параллакс обложки и вибрация текста на обложках отсутствуют
  (`ui-and-shaders.md` §2 пп. 1, 4, 5).
- ТЗ: системные материалы/`glassEffect` на функциональном слое каждого экрана (хедеры,
  контролы плеера, шиты); запрещена самодельная прозрачность (см. G6).

### 🟠 G2. Общее состояние загрузки/ошибки в `AppModel`
- Файл: `ios/MusicBox/App/MusicBoxApp.swift` (`isLoading`, `errorMessage` — один на всё).
- Параллельные `loadAlbums` + `loadFavorites` в `LibraryView` гоняют один флаг: первый
  завершившийся сбрасывает `isLoading`, пока второй ещё грузится; ошибка `loadFavorites`
  «протекает» в оверлей альбомов и наоборот.
- ТЗ: per-ресурс состояние (например, `enum LoadState` на коллекцию или per-screen
  `@State`), либо отдельные поля ошибок; `errorMessage` глобальный — убрать.

### 🟠 G3. Локализация отсутствует (String Catalog)
- Все пользовательские строки захардкожены по-русски; `.xcstrings`/`Localizable` в проекте нет.
- `ios.md` §4: «Локализация: ru/en (String Catalogs)».
- ТЗ: завести String Catalog, вынести все строки `Features/*.swift`, `App/*.swift`;
  технические `error.localizedDescription` заменить на локализованные сообщения + маппинг кодов.

### 🟠 G4. Недоступные кнопки-сердечки и мелкие тап-таргеты
- Файлы: `LibraryView.swift` (стр. 61–65), `FavoritesView.swift` (стр. 30–36),
  `AllTracksView.swift` (стр. 26–32), `PlaylistsView.swift` (стр. 15–21).
- `Image(systemName:)` без `.accessibilityLabel`, дефолтный размер < 44 pt — нарушение
  `ui-and-shaders.md` §2 п.6 (тап-таргеты ≥ 44 pt) и VoiceOver-требований.
- ТЗ: `Button` → `.frame(minWidth: 44, minHeight: 44)` + `.contentShape(Rectangle())` +
  `.accessibilityLabel(isFavorite ? "Убрать из избранного" : "В избранное")`.

### 🟠 G5. Отсутствуют экраны из `ios.md` §3
- Поиск (`.searchable` + подсказки) — **нет** (при этом `mbcoreSearch`/`CoreClient.search`
  готовы, фаза 1); Артист — **нет** (`mbcoreArtists`/`Artist` готовы, фаза 1); «Добавить
  музыку» (формы `formSchema`, ленты `FeedSection`) — частично (только тумблеры аддонов и
  file-импорт); «Для тебя» — нет (фаза 4); «Друзья» — нет (фаза 3); «Настройки» (сервер/
  аддоны/квоты/приватность/паки) — частично (`ServerView` без квот/приватности/паков).
- ТЗ: Поиск и Артист — сейчас (фаза 1, всё готово в ядре); остальные — по фазам с
  системными формами (`Form`), а не заглушками.

### 🟡 G6. Самодельная прозрачность/тень поверх стекла
- Файл: `PlayerState.swift` (`MiniPlayerView`, стр. 162) — `.shadow(color: .black.opacity(0.15),
  radius: 12, y: 4)` на стекле. `ui-and-shaders.md` §2 п.3 запрещает фиксированную альфу
  кастомных эффектов (не уважает слайдер прозрачности iOS 27).
- ТЗ: системную тень/материал, не фиксированную `.opacity` поверх `glassEffect`.

### 🟡 G7. Дублирование и нелокализованное форматирование времени
- `timeString` скопирован в `AlbumView`/`FavoritesView`/`AllTracksView`;
  `String(format: "%d:%02d")` не учитывает час (75:03), не локализован, не озвучивается
  адекватно VoiceOver.
- ТЗ: один общий форматер (`Duration.formatted`/`DateComponentsFormatter`), длительности
  через `.accessibilityValue`.

### ⚪ G8. Противоречие документации по deployment target
- `project.yml` — iOS 26.0; `ui-and-shaders.md` §1 — «минимальная версия iOS 26»; но
  `roadmap.md` («iOS-CI починен») — «цель iOS 18.0 … Liquid Glass 26+ через `if #available`».
  В коде `.glassEffect` используется без `if #available`.
- ТЗ: выровнять (target 26 → убрать упоминание 18.0/`if #available`; либо target 18 →
  обернуть glassEffect и согласовать `ui-and-shaders.md`).

---

## 3. Поэкранные находки

### RootView (`App/RootView.swift`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| R1 | 🟠 | Таб-бар «Лента/Избранное/Сервер» не соответствует модели экранов §3: нет «Библиотеки» как главного экрана, «Добавить музыку», «Настройки»; библиотека спрятана в «Избранное» | Пересобрать вкладки: главная — Библиотека (сетки/сегменты); отдельно Добавить/Настройки |
| R2 | 🟡 | `showSetup = !UserDefaults.standard.bool(...)` — персист-логика в `@State`-инициализаторе | Перенести флаг онбординга в `AppModel` |
| R3 | ⚪ | `.tabItem` (устаревший в iOS 26) + мини-плеер с хардкодом `.padding(.bottom, 60)` поверх плавающего таб-бара | `Tab` API; позиционировать мини-плеер без магического отступа (`safeAreaInset`) |

### LibraryView (`Features/LibraryView.swift`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| L1 | 🟠 | `List` строк вместо «сеток альбомов/артистов/годов + сегментов» (§3); нет крупного заголовка библиотеки (§2 п.4) | `LazyVGrid` обложек + `Picker`/сегменты (Альбомы/Артисты/Годы/Жанры), large title |
| L2 | 🟡 | Нет пустого состояния при 0 альбомов | `ContentUnavailableView` |
| L3 | 🟡 | Оверлей ошибки = глобальный `model.errorMessage`, не dismissible, ловит ошибки избранного | Per-screen ошибка + кнопка закрытия |
| L4 | 🟡 | Сердечко без лейбла/44pt (см. G4) | G4 |
| L5 | ⚪ | `NavigationLink(value: album)` опирается на `navigationDestination` родителя (FavoritesView) — хрупко | Локальный `navigationDestination(for: Album.self)` |

### AlbumView (`Features/AlbumView.swift`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| A1 | 🟠 | Нет обложки-героя под хедером с параллаксом и стеклянного хедер-бара (§2 пп.1,4; §3 «Альбом») — обложка просто 240 pt в секции списка | Hero-заголовок: обложка edge-to-edge + `.glassEffect`/`.toolbarBackground` + параллакс при скролле |
| A2 | 🟡 | Название/исполнитель/год только в `navigationTitle` + section-header, нет hero-блока и вибрации текста на обложке (§2 п.5) | Hero-блок title/artist/year; вибрация для текста на обложках |
| A3 | ⚪ | `.alert(isPresented: .constant(errorMessage != nil))` — анти-паттерн | Явный `@State var showError` |
| A4 | ⚪ | Нет пустого состояния при 0 треков; `75:03` для >1 ч | `ContentUnavailableView`; общий форматер (G7) |
| A5 | ⚪ | Обложка берётся из `detail?.coverUrl` (появляется только после загрузки), хотя `album.coverUrl` доступен сразу | Показывать `album.coverUrl` немедленно |

### ConnectionView (`Features/ConnectionView.swift`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| C1 | 🟡 | Проверка подключения и `serverSetupDone` (бизнес) в View | Перенести в `AppModel`/`mbcore` |
| C2 | 🟡 | `statusMessage = error.localizedDescription` — сырой технический текст | Локализованные сообщения + маппинг ошибок |
| C3 | ⚪ | Нет валидации URL и спиннера (только текст «Проверяем…») | Проверка `URLComponents` + `ProgressView` |

### ServerView (`Features/ServerView.swift`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| S1 | 🟡 | Не «Настройки» по спеке: нет квот/приватности/паков/Funkwhale-выключателя; XMPP/Telegram — заглушки, хотя серверные bridge-аддоны уже есть | Секции настроек (по фазам), реальные конфиги аддонов вместо заглушек |
| S2 | ⚪ | `PlaceholderScreen` с «hammer» для реально существующих серверных возможностей | Заменить на настоящие экраны |

### ProvidersView (`Features/ProvidersView.swift`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| P1 | 🟠 | `Toggle("", isOn:)` + `.labelsHidden()` без accessibility label → VoiceOver не объявляет, что переключает | `.accessibilityLabel(provider.name)` + значение вкл/выкл |
| P2 | 🟡 | Нет форм конфигурации аддонов (`formSchema`) — только вкл/выкл; не показаны `status`/`version`/`capabilities` | Конфиг-формы из `formSchema`, строка статуса/версии |
| P3 | 🟡 | Нет состояний загрузки/ошибки/пустоты; ошибка переключения не видна, нет отката тумблера | `ProgressView` + `ContentUnavailableView` + error + откат |
| P4 | ⚪ | `Binding.get` читает `provider.enabled` из замыкания `ForEach` — анимация/откат рваные | Хранить состояние в `@Observable` модели, а не в замыкании |

### FavoritesView (`Features/FavoritesView.swift`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| F1 | 🟠 | Плитки «Альбомы/Треки/Плейлисты» ведут на **все** объекты, а не на избранные; `favAlbums`/`favPlaylists` загружаются, но нигде не отображаются | Экраны избранных альбомов/плейлистов (или фильтр) |
| F2 | 🟡 | Кастомная компоновка `GeometryReader` 2/3 + 1/3 — нестандартна, ломается при ротации/малых экранах | Стандартная структура (`Section`+колонки / вложенный `TabView`) |
| F3 | ⚪ | `heart.slash` для «убрать» без лейбла | G4 + явная семантика |
| F4 | ⚪ | Нет отображения ошибки загрузки избранного | Per-screen error |

### AllTracksView (`Features/AllTracksView.swift`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| T1 | 🟡 | Нет индикатора загрузки и ошибки (только пустое состояние) | `ProgressView` + error |
| T2 | ⚪ | Сердечко без лейбла/44pt | G4 |

### PlaylistsView (`Features/PlaylistsView.swift`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| PL1 | 🟡 | Нет пустого/загрузочного/ошибочного состояний; строки без перехода (нет детали плейлиста) | Состояния + экран плейлиста (или убрать интерактивность) |
| PL2 | ⚪ | `Label("\(count)", music.note)` — VoiceOver читает число отдельно | `accessibilityLabel` всей строки |

### ImportView (`Features/ImportView.swift`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| I1 | 🟠 | Поллинг статуса задачи и таймаут — в View (см. V7) | В `mbcore`/`AppModel` |
| I2 | 🟠 | `Data(contentsOf:)` целиком на main (см. V8) | Фоновое/потоковое чтение |
| I3 | 🟡 | `JobStatus.progress` не отображается; поллинг не отменяется при уходе с экрана | Прогресс-бар + `Task` cancellation |
| I4 | ⚪ | Статусы `.green`/`.red` без `accessibilityValue` | Цвет + текст + VoiceOver-значение |

### ProfileView (`Features/ProfileView.swift`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| PF1 | 🟡 | Сырые технические ярлыки «actor»/«instance» (не локализованы) | Человекочитаемые подписи |
| PF2 | ⚪ | Отключена автокапитализация у имени; нет лимита 100 символов клиентски | Разрешить капитализацию; ограничить длину |
| PF3 | ⚪ | Нет VoiceOver-объявления результата сохранения | `.accessibilityAnnouncement`/live region |

### FeedView (`Features/FeedView.swift`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| FE1 | 🟠 | `ContentUnavailableView("Лента пуста")` показывается **безусловно** внизу, даже при наличии контента | Условный показ (`recentPlays.isEmpty && recommendations.isEmpty`) |
| FE2 | 🟡 | `play.playedAt.prefix(16)` — сырой ISO-таймстамп | `Date` + `RelativeDateTimeFormatter`/`formatted` |
| FE3 | 🟡 | Нет состояний загрузки/ошибки | `ProgressView` + error |
| FE4 | ⚪ | Рекомендации не кликабельны (`actions` игнорируются); `artist + " · " + reason` | Действия карточек + локализованный текст |

### Плеер (`PlayerView.swift`, `PlayerState.swift`, `MiniPlayerView`)
| # | Sev | Проблема | ТЗ |
|---|---|---|---|
| PP1 | 🟠 | Плеер не соответствует §3 «Сейчас играет»: заглушка `waveform` вместо полноэкранной обложки, нет blur-фона-расширения, нет синхронных текстов, нет очереди-шита | Обложка + blur-фон + очередь-шит + тексты (по фазам) |
| PP2 | 🟠 | Нет слайдера прогресса/перемотки и отображения времени (timeObserver есть, но UI не использует) | `Slider` прогресса + seek + длительность |
| PP3 | 🟡 | Play/pause `.font(.system(size: 64))` — фиксированный размер (игнорирует Dynamic Type), без accessibility label | Семантический размер + `.accessibilityLabel("Пауза"/"Играть")` |
| PP4 | 🟡 | `PlayerState` не наблюдает `AVPlayerItem.status`/`DidPlayToEndTime` → ошибки молчат, `isPlaying` не сбрасывается по окончании, нет автоперехода | KVO `status`/`ended` + обработка ошибок |
| PP5 | 🟡 | Now Playing без `MPMediaItemPropertyArtwork` (пустой локскрин) | Обложка в `nowPlayingInfo` |
| PP6 | 🟡 | Нет обработки прерываний аудио-сессии (звонок/смена маршрута) | `AVAudioSession.interruptionNotification`/`routeChangeNotification` |
| PP7 | 🟡 | Клиент не отправляет scrobble (`play`/`complete`) — «Недавно прослушанные»/рекомендации не наполняются с устройства (в C-API нет `mbcoreScrobble`) | Добавить scrobble в `mbcore` + вызов из `PlayerState` |
| PP8 | ⚪ | Мини-плеер без обложки и прогресса; хардкод `.padding(.bottom, 60)`; кастомная тень на стекле | Обложка + прогресс; позиционирование через `safeAreaInset`; системная тень |

---

## 4. Консолидированное ТЗ (приоритеты)

**Блок A — устранить нарушения границы «Swift — только UI» (до полировки UI):**
1. Сериализовать/убезопасить `CoreClient` (V1).
2. Избранное в `mbcore` (V2), seed-рекомендаций в `mbcore` (V3).
3. Обложки через `mbcore` с дисковым кэшем + абсолютные URL (V4, V5).
4. Токен в Keychain, флаг онбординга в `AppModel` (V6).
5. Поллинг/чтение файлов импорта — в `mbcore`/фон (V7, V8).

**Блок B — глобальная доступность/локализация/состояния:**
6. String Catalog ru/en (G3).
7. Per-resource состояние загрузки/ошибки вместо глобального (G2).
8. Лейблы + тап-таргеты ≥44 pt у сердечек и контролов (G4).
9. Общий форматер длительности (G7).

**Блок C — Liquid Glass / соответствие экранам §3:**
10. Материалы/стекло на хедерах и контролах всех экранов; убрать самодельную прозрачность (G1, G6).
11. Библиотека: сетки + сегменты + крупный заголовок (L1); Поиск и Артист (G5).
12. Альбом: hero + параллакс + вибрация (A1, A2).
13. Плеер: обложка/blur/слайдер/очередь/тексты + надёжность (PP1–PP7).
14. Таб-бар по модели экранов (R1); исправить FE1 (пустое состояние ленты) и F1 (плитки избранного).

**Блок D — мелочи:** анти-паттерны `.alert(isPresented: .constant)`, `timeString`-дубли,
заглушки вместо реальных экранов, прогресс импорта, `playedAt`-формат.

---

## Приложение: проверенные файлы

`ios/MusicBox/App/{MusicBoxApp,RootView}.swift`,
`ios/MusicBox/Net/MBCore.swift`, `ios/MusicBox/Bridge/MbcoreC.h`,
`ios/MusicBox/Models/Models.swift`,
`ios/MusicBox/Features/{LibraryView,AlbumView,ConnectionView,ServerView,ProvidersView,FavoritesView,FeedView,AllTracksView,PlaylistsView,ImportView,ProfileView,RemoteArtwork,PlayerView}.swift`,
`ios/MusicBox/Player/PlayerState.swift`, `ios/project.yml`, `ios/README.md`.
