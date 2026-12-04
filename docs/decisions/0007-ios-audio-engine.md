# ADR-0007: Аудио-движок iOS

- **Статус:** принято
- **Дата:** 2026-12-04

## Контекст

Плеер должен стримить ALAC/AAC/MP3 с сервера, работать в фоне, с наушников и AirPlay;
в фазе 5 нужен PCM-тап для FFT-шейдеров и кроссфейд. Подробности — [ios.md](../ios.md),
[client-core.md](../client-core.md).

## Решение

1. В `mbcore` — только SPI `PlayerEngine` (set_uri/play/pause/seek/position/duration/
   subscribe_spectrum/destroy); состояние очереди — в ядре.
2. **Фаза 1 — `AVPlayerEngine`**: AVQueuePlayer; ALAC/AAC-MP4-стримы и MP3-original; гаплесс;
   системная интеграция из коробки (MPNowPlayingInfoCenter, MPRemoteCommandCenter, фон,
   AirPlay). Заголовки авторизации — `AVURLAssetHTTPHeaderFieldsKey`.
3. **Фаза 5 — `CustomEngine`**: AVAudioEngine + AudioToolbox (ручной PCM-декодинг) — FFT-тап,
   кроссфейд, эквалайзер. Вводится после стабильного AVPlayerEngine, за тем же протоколом;
   выбор движка — настройка, дефолт AVPlayer.

## Последствия

- Отклонены: собственный декодер с фазы 1 (риск и объём), FFmpeg/VLCKit на клиенте (лишняя
  зависимость — транскодит сервер), Opus-доставка (AVPlayer не стримит).
- Офлайн: локальные FLAC играются нативно (iOS 11+); скачанное хранится в выбранном качестве.
