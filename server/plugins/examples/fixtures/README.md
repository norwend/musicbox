# Пример: fixtures-аддон (`import.source`)

Тестовый источник импорта: копирует аудиофайлы из `source_dir` (параметр задачи) в
`staging_dir` — каталог, который сервер подставляет в `params` запроса `POST /import`.
После завершения `importSubmit` сервер сканирует staging и индексирует файлы в библиотеку.

## Сборка

```sh
cmake -S server/plugins/examples/fixtures -B server/plugins/examples/fixtures/build -G Ninja
cmake --build server/plugins/examples/fixtures/build
cp server/plugins/examples/fixtures/build/libfixtures_addon.so build/plugins/
```

## Использование

```sh
curl -X POST -H "Authorization: Bearer musicbox-dev" -H 'Content-Type: application/json' \
  -d '{"source":"org.musicbox.example.fixtures","params":{"source_dir":"/path/to/files"}}' \
  http://127.0.0.1:18080/api/v1/import
# → {"id":"job-1","status":"queued"}
curl -H "Authorization: Bearer musicbox-dev" http://127.0.0.1:18080/api/v1/jobs/job-1
# → {"status":"done","result":{"copied":1,"imported":1,"staging":"..."}, ...}
```

`defaultEnabled: true` — аддон активен сразу после загрузки. Реестр и E2E — в
[scripts/e2e-plugins.sh](../../../../scripts/e2e-plugins.sh).
