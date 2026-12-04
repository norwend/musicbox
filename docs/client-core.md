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

## 2. Модули: API — заголовки, внутри — модули где можно

`mbcore` должен собираться и там, где модули не готовы (apple-clang — поддержка partial,
`import std;` Apple не поставляет). Поэтому **никаких фасадов**: публичный API — обычные
заголовки `include/mbcore/*.hpp` (C++23); внутри — собственные именованные модули там, где
тулчейн поддерживает (Linux, Android NDK), через `try_compile`-пробу в CMake:

- `__cpp_modules` + мини-тест `import std;` → модули используются (включая `import std;`);
- нет `import std;` → только свои именованные модули + `<…>`;
- модулей нет (старый apple-clang) → те же исходники собираются заголовками, **без правок кода**.

Обе ветки (модули/заголовки) собираются и проходят тесты в CI. Когда apple-clang получит
полноценные модули — модульный API станет возможен, решение пересмотрим отдельным ADR.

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

## 7. Офлайн-менеджер

Реализовано (фаза 1): `include/mbcore/offline.hpp` — `OfflineManager`, C-API
`mbcoreOfflineDownload/List/Remove` в [capi.h](../core/include/mbcore/capi.h).

**Модель** — `OfflineTrack { track_id, title, artist, album, path, total_bytes,
downloaded_bytes, state ("ready"|"failed"), etag }`. `track_id` — строка, как в API.

**Манифест** — `dir/manifest.json`: JSON-массив записей треков (поля выше). Записывается
атомарно (временный файл + `rename`). `path` хранится относительным (имя файла ==
`track_id`), файлы лежат рядом с манифестом; `downloaded_bytes` у записи `failed` — точка
докачки. Отсутствующий манифест == пустая библиотека.

**Скачивание и докачка** (`download`):

- идемпотентность: если файл на месте и его размер == `total_bytes` → `ready` без HTTP;
  манифест при этом чинится (например, `failed` → `ready`);
- частичный файл докачивается `GET` с `Range: bytes=<downloaded>-`; ответ 206 с
  `Content-Range: bytes a-b/total` парсится и проверяется (`a == downloaded`, длина тела);
- ответ 200 (сервер не поддержал Range) → файл переписывается с нуля;
- 416 → если на диске уже `total` байт, манифест доводится до `ready` без перекачки.

**Квота** — конструктор принимает `quota_bytes` (по умолчанию 2 GiB,
`MBCORE_OFFLINE_DEFAULT_QUOTA_BYTES` в C-API). Перед записью сумма размеров остальных
файлов + целевой `total` сверяется с квотой; превышение → ошибка со статусом 507
(Insufficient Storage), файл не создаётся. `used_bytes()` — фактический размер файлов из
манифеста.

**Целостность** — после записи размер файла сверяется с `total` (из `Content-Range` /
`Content-Length` / длины тела); расхождение → `state: "failed"` с сохранением точки
докачки и ошибка. ETag из ответа сохраняется в манифесте. **Будущее:** сверка контента по
sha256 — на сервере поля контент-хеша пока нет; условные запросы (`If-Range`/`If-None-Match`)
по ETag — когда сервер начнёт его стабилизировать.

**Примечания:** авторизацию стрима менеджер не навешивает (это забота транспорта/подписи
URL, как в остальном mbcore); потокобезопасность — один поток на менеджер, как у всего ядра.
Юнит-тесты — `core/tests/test_offline.cpp` (докачка с «обрывом», квота, remove, fallback на
200, C-API), собираются и гоняются ctest.
