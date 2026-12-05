# Телеграм-бот (инлайн-поиск треков)

> Бот — аддон сервера, а не скрейпер: он читает библиотеку MusicBox и превращает её в
> инлайн-результаты Telegram, но сам ничего не скачивает и не дублирует.

## 1. Идея и UX

Пользователь в любом чате пишет боту `@musicbox-server-bot <имя трека>` — над строкой
ввода появляется список треков (inline query). Тап по треку присылает «плашку»:

- 10-секундное аудио-превью (воспроизводится прямо в карточке);
- название и исполнитель;
- кнопка «Открыть на сервере» — ссылка на полный стрим трека на MusicBox.

```
@musicbox-server-bot Alpha
    └─ (inline) ♪ Alpha — Test Artist · 10-сек превью
                   [Открыть на сервере]
```

## 2. Архитектура

```
Telegram (api.telegram.org)
   ▲  HTTPS getUpdates (long-poll) / answerInlineQuery
   │
Telegram-бот (аддон org.musicbox.telegrambot, capability bot.telegram)
   ├─ token, server_url, server_token, public_url  ← конфиг провайдера (config_json)
   │
   ├─ inline_query → GET {server_url}/api/v1/search?q=…&limit=10   (Bearer server_token)
   │
   └─ answerInlineQuery:
        results[].type = "audio"
        audio_url = {public_url}/api/v1/tracks/{id}/preview?token={server_token}
        reply_markup.inline_keyboard[0] = { text: "Открыть на сервере",
                                            url: {public_url}/api/v1/tracks/{id}/stream?token={server_token} }
```

- **Аддон** (`server/plugins/examples/telegrambot/`): `.so` с ABI `mb.plugin`,
  собственный HTTPS-клиент на OpenSSL, поток long-polling `getUpdates` (offset по
  `update_id`), graceful shutdown через `shutdown(fd)`.
- **Серверная поддержка** (нужна, потому что Telegram ходит по URL **без заголовков**):
  - `GET /api/v1/tracks/{id}/preview?fmt=m4a|mp3&token=…` — 10-сек превью (ffmpeg,
    кэш в `data/preview/`, `Cache-Control: public`);
  - авторизация `?token=` (constant-time сравнение) для `stream` и `preview`;
    Bearer и подпись федерации работают как раньше (приоритет Bearer → подпись → `?token`).

## 3. Конфиг провайдера (`GET/PATCH /api/v1/providers/{id}/config`)

| Ключ | Назначение |
|---|---|
| `token` | токен Telegram-бота (от @BotFather); пусто — лог-режим, бот не поллит |
| `server_url` | адрес MusicBox-сервера для поиска (например `http://127.0.0.1:18080`) |
| `server_token` | Bearer-токен MusicBox для поиска |
| `public_url` | публичный адрес сервера для ссылок/превью (как его видит Telegram) |

Включение: `PATCH /api/v1/providers/org.musicbox.telegrambot {"enabled": true}` +
записать конфиг выше.

## 4. Ограничения и TODO

- Telegram Bot API — всегда HTTPS: в аддоне используется TLS-клиент на OpenSSL
  (проверка сертификатов стандартными путями). Это **не** STARTTLS XMPP — отдельная вещь.
- Тип результата — `InlineQueryResultAudio` (аудио-карточка). «Красивую» карточку-превью
  в стиле ИИ-фич (текст «♪ Альбом · Исполнитель · 3:42» + превью-картинка) можно добавить
  вторым вариантом через `InlineQueryResultArticle` — тот же бот, другой тип результата.
- Превью транскодируется на лету и кэшируется; первый запрос к непрослушанному треку
  занимает время ffmpeg (~1–2 с).
- Секретность: `?token=` виден в URL — используется только для медиа-эндпоинтов и только
  по вашему желанию; при подключённом reverse-proxy логгирование URL нужно отключить.

## 5. Статус

**Реализовано и проверено:**
- аддон `org.musicbox.telegrambot` (`server/plugins/examples/telegrambot/`): манифест, конфиг через
  `configure()` из `config_json`, поток long-poll `getUpdates` (offset по `update_id`, backoff 3 с),
  `inline_query` → `/api/v1/search` → `answerInlineQuery` (`InlineQueryResultAudio`: превью,
  подпись, кнопка «Открыть на сервере»), graceful shutdown (`shutdown(fd)` + join);
- HTTPS-транспорт на OpenSSL: TLS 1.2+, SNI, проверка сертификата системными корнями,
  таймауты, ответ по Content-Length/chunked; лог-режим без токена;
- функциональный харнесс с фейковыми Telegram Bot API и MusicBox (`build/tmp/telegrambot-test`,
  в поставку не входит): payload, поиск с Bearer, мгновенный shutdown при висящем long-poll — PASS;
- сборка `make -C server/plugins/examples/telegrambot` и полный E2E сервера — зелёные;
- серверная поддержка: `/preview` (10 с, m4a/mp3) и `?token=` для `stream`/`preview` (коммит `c28c6ca`).

**Не проверено вживую:** с машины разработки недоступен `api.telegram.org` (TCP-таймаут), поэтому
реальный обмен с Bot API не прогонялся; TLS-путь проверен на внешнем HTTPS-хосте. Для живого
теста нужны бот от @BotFather и публичный `public_url` (reverse-proxy/tunnel).
