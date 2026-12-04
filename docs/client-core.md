# Клиентское C++-ядро `mbcore`

> Принцип: **Swift — только UI**. Вся бизнес-логика клиента — в кросс-платформенной статической
> библиотеке `mbcore` (C++23). Её же использует будущий Android-клиент (через DSL-рендерер,
> [dsl.md](dsl.md)). Подробности решения — [ADR-0010](decisions/0010-client-core-cpp.md).

## 1. Границы

**Внутри `mbcore`** (платформонезависимо, без UI и без аудио-I/O):

- модели/DTO (общие с сервером — пакет `mb-common`: пути API, JSON-схемы, plain-headers);
- сеть: REST-клиент (auth, пагинация, retry) + WebSocket-клиент (события сервера);
- репозиторий библиотеки: индекс, инкрементальная синхронизация, кэш обложек на диске;
- очередь воспроизведения: состояние, shuffle/repeat, история, управление;
- офлайн-менеджер: скачивание с resume, квота, политика качества;
- избранное/плейлисты (локальный кэш + синк с сервером);
- федеративный клиент: подписки, публикация Listen, обработка входящих (фаза 3);
- скробблинг-клиент (события для last.fm-аддона сервера);
- обработка контент-контрактов аддонов ([addons.md](addons.md) §6): ReleaseCard/FeedSection/…;
- визуализатор: OpenGL ES 3.0 (GLSL ES 3.00) рендерер эффектов — общий код для iOS/Android;
  платформа даёт поверхность (`CAEAGLLayer`/EGL) и сенсоры ([ADR-0011](decisions/0011-graphics-api.md)).

**Вне `mbcore`** (нативные слои):

- аудио-декодинг и воспроизведение — за SPI `PlayerEngine` (§3): iOS — AVPlayer (фаза 1),
  CustomEngine/AVAudioEngine (фаза 5); Android — Media3/ExoPlayer;
- UI — SwiftUI (iOS), позже DSL-рендерер (Android);
- ключи/креденшелы — Keychain (iOS) / Keystore (Android) через callback-интерфейс.

## 2. Модульная политика: module-first с автопробой

Проблема: модули C++20 поддерживаются на Linux/NDK-clang, но у apple-clang поддержка
**partial** ([cppreference: Modules — Apple Clang 10.0.1 partial](https://en.cppreference.com/w/cpp/compiler_support/20)),
и Apple не поставляет предсобранный `import std;`. Поэтому:

1. Реализация `mbcore` пишется **классическими заголовками** (`include/mbcore/…`).
2. Модульные интерфейсы — **тонкие `.cppm`-фасады**: `export module mbcore.library; export import "library.hpp";` (header-unit) либо реэкспорт нужных объявлений.
3. CMake при конфигурации **пробирует тулчейн** (`try_compile`):
   - `__cpp_modules` + мини-тест с `import std;` → полный модульный режим;
   - нет `import std;` → модули своих фасадов + `<…>` внутри (режим «named-only»);
   - нет модулей вовсе (старый apple-clang) → фасады не собираются, всё идёт заголовками.
4. На Apple-платформах при желании: самостоятельная сборка `std.cppm` из libc++ (как описано
   в [инструкциях libc++](https://libcxx.llvm.org/Modules.html)) — опция, не требование.

**Инвариант:** обе ветки (модули/заголовки) собираются в CI и дают идентичные результаты —
тесты гоняются на обеих. Исходники при смене ветки **не правятся**.

## 3. SPI плеера (C-интерфейс)

```c
/* mbcore/player_spi.h */
typedef struct mb_player mb_player;                 /* реализуется платформой */
typedef struct {
    void (*set_uri)(mb_player*, const char* uri, const char* fmt); /* stream URL */
    int  (*play)(mb_player*);
    int  (*pause)(mb_player*);
    int  (*seek)(mb_player*, double seconds);
    double (*position)(const mb_player*);
    double (*duration)(const mb_player*);
    /* FFT-тап для визуализации (фаза 5): */
    int  (*subscribe_spectrum)(mb_player*, void (*cb)(const float* bins, size_t n, void* user), void* user);
    void (*destroy)(mb_player*);
} mb_player_vtable;
```

`mbcore` владеет состоянием очереди и отдаёт движку только команды; движок сообщает о
событиях (ended/failed/position) колбэками. Crossfade/EQ — опции CustomEngine, ядро о них не знает.

## 4. Мост Swift ↔ C++

- Публичный C API: `include/mbcore/mbcore.h` — opaque-указатели (`mbcore_client_t*`), функции с
  префиксом `mbcore_`, колбэки + user_data; ошибки — коды (`mbcore_error_t`) + сообщение
  (исключения через границу не летят, ownership-конвенции описаны в заголовке).
- Тонкая ObjC++-прослойка (ARC поверх C API).
- Swift-обёртки: async/await (continuations), `@Observable`-объекты состояния для SwiftUI.
- Экспериментальный Swift-C++ interop **не используем** — C-граница стабильнее и идентично
  ложится на JNI для Android.
- Memory-safety границы: sanitizers (ASan/UBSan) на Linux-раннерах, fuzz-прогон парсеров JSON.

## 5. Сборка и матрица платформ

| Платформа | Сборка | Где |
|---|---|---|
| Linux (нативная) | CMake + GCC ≥15 или Clang ≥19 | локально и CI (ubuntu) — основная масса тестов |
| iOS | статическая библиотека, кросс-компиляция (ios.toolchain или SwiftPM-таргет) | CI macOS-раннер (см. [ios.md](ios.md) §6) |
| Android | NDK (clang) кросс-компиляция | CI Linux-раннер |

Зависимости `mbcore` держим минимальными: системные (стандартная библиотека, опц. Boost.Asio
для WS — решение при реализации фазы 1; альтернатива — лёгкий HTTP на std). JSON — nlohmann
или Boost.JSON (согласовать с сервером; в `mb-common` схемы описываются независимо).

## 6. Тестирование

- Unit/интеграционные — на Linux нативно (основная масса): репозиторий, очередь, офлайн-менеджер,
  контракты, синк против mock-сервера.
- Smoke обеих веток сборки (модули/заголовки) — обязателен в CI.
- Кросс-компиляция под iOS/Android — компилируется и линкуется (без прогона).
- GL-рендерер — на Linux через Mesa EGL (surfaceless): та же кодовая база, golden-тесты кадров.
- Поведение UI-слоя — снапшоты/симулятор на macOS-раннере ([ios.md](ios.md) §6).
