# mbcore

Общее C++-ядро клиентов MusicBox (iOS/Android): модели, API-клиент, очередь
воспроизведения, библиотека. Транспорт — абстракция `mbcore::HttpClient`:
POSIX-реализация для Linux/Android, на iOS — адаптер над URLSession.

## Сборка и тесты

```sh
nix develop path:$PWD/infra#server -c bash -c \
  'cmake -S core -B build/core -G Ninja && cmake --build build/core && ctest --test-dir build/core --output-on-failure'
```

## Интеграционный тест против живого сервера

```sh
# терминал 1: сервер (см. server/README.md)
MBCORE_BASE_URL=http://127.0.0.1:18080 MBCORE_TOKEN=musicbox-dev ./build/core/mbcore-integration
```

Проверяет: альбомы → альбом с треками → поиск → Range-запрос (206, 100 байт,
`Content-Range`).

## Состав

| Файл | Роль |
|---|---|
| `include/mbcore/http.hpp` | `HttpRequest/HttpResponse`, интерфейс `HttpClient` |
| `include/mbcore/models.hpp` | `Artist/Album/Track` |
| `include/mbcore/api.hpp` | `ApiClient` (albums/album/artists/search/stream_url, upload/job) |
| `include/mbcore/queue.hpp` | `Queue` (shuffle/repeat/select/advance) |
| `include/mbcore/library.hpp` | `Library` (альбомы, поиск, избранное) |
| `include/mbcore/http_posix.hpp` | POSIX-транспорт (dev, Linux/Android) |

Следующий шаг: C-API мост (`mbcore.h`) + SwiftUI-каркас по [docs/client-core.md](../docs/client-core.md).

C-API (`include/mbcore/capi.h`): `mbcoreUpload(filename, data, data_len)` — multipart-загрузка
файла на `/api/v1/upload` (сырые байты, `\0` допустим) → `{"id","status"}`;
`mbcoreJobGet(job_id)` — JSON задачи `{"id","kind","status","progress","log","result","error"}`.
