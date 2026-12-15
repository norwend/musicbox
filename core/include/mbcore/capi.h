/* mbcore/capi.h — C-API над mbcore для нативных клиентов (Swift/ObjC, JNI).
 *
 * Правила:
 *  - строки, возвращённые через char** (JSON, URL, ошибки), освобождаются mbFree();
 *  - коды возврата: MBCORE_OK = 0, иначе — см. MBCORE_ERR_*;
 *  - потокобезопасность: один `MbcoreClient` можно вызывать из нескольких потоков
 *    одновременно: HTTP-вызовы конкурентны (на каждый запрос — своё соединение);
 *    очередь воспроизведения, кэш избранного и артворк-кэш сериализуются
 *    внутренними мьютексами. `mbFree` — потокобезопасна.
 */
#ifndef MBCORE_CAPI_H
#define MBCORE_CAPI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MbcoreClient MbcoreClient;

#define MBCORE_OK 0
#define MBCORE_ERR_INVALID_ARG 1
#define MBCORE_ERR_TRANSPORT 2
#define MBCORE_ERR_HTTP 3
#define MBCORE_ERR_INTERNAL 4

MbcoreClient* mbcoreClientCreate(const char* baseUrl, const char* token);
void mbcoreClientDestroy(MbcoreClient* client);

/* JSON-ответы в формате API: {"items":[...]} для списков, объект — для album. */
int mbcoreAlbums(MbcoreClient* client, const char* sort, char** out_json, char** out_err);
int mbcoreAlbum(MbcoreClient* client, int64_t album_id, char** out_json, char** out_err);
int mbcoreArtists(MbcoreClient* client, char** out_json, char** out_err);
int mbcoreSearch(MbcoreClient* client, const char* query, char** out_json, char** out_err);
int mbcoreStreamUrl(MbcoreClient* client, int64_t track_id, char** out_url, char** out_err);

/* ---- MVP: данные для iOS-клиента ----
 * Возвращают JSON (освобождается mbFree()): {"items":[...]} для списков,
 * {"status":"updated"} для setEnabled. mbcorePlaylistDetail (API-1) отдаёт
 * объект плейлиста с полем items:[Track…] (Track — как в /library/tracks);
 * mbcorePlaylistCreate (API-4) создаёт плейлист и возвращает JSON плейлиста;
 * mbcorePlaylistAddTrack/RemoveTrack (API-5) меняют треки плейлиста —
 * {"status":"updated"}.
 * При ошибке возвращают NULL и пишут текст ошибки в *out_err.
 */
char* mbcoreTracks(MbcoreClient* client, char** out_err);
char* mbcorePlaylists(MbcoreClient* client, char** out_err);
char* mbcorePlaylistDetail(MbcoreClient* client, const char* playlist_id, char** out_err);
char* mbcorePlaylistCreate(MbcoreClient* client, const char* name, const char* description,
                           char** out_err);
char* mbcorePlaylistAddTrack(MbcoreClient* client, const char* playlist_id, const char* track_id,
                             char** out_err);
char* mbcorePlaylistRemoveTrack(MbcoreClient* client, const char* playlist_id,
                                const char* track_id, char** out_err);
char* mbcoreProviders(MbcoreClient* client, char** out_err);
char* mbcoreProviderSetEnabled(MbcoreClient* client, const char* provider_id, int enabled,
                               char** out_err);

/* ---- MVP: избранное и недавно прослушанное ----
 * Возвращают JSON (освобождается mbFree()):
 *   favorites  → {"tracks":[...],"albums":[...],"playlists":[...]};
 *   favoriteSet → {"status":"updated"} (kind: "track"|"album"|"playlist", on != 0 → POST);
 *   playsRecent → {"items":[{"track":{...},"played_at":"..."}]}.
 * При ошибке возвращают NULL и пишут текст ошибки в *out_err.
 */
char* mbcoreFavorites(MbcoreClient* client, char** out_err);
char* mbcoreFavoriteSet(MbcoreClient* client, const char* kind, const char* item_id, int on,
                        char** out_err);
char* mbcorePlaysRecent(MbcoreClient* client, int limit, char** out_err);

/* ---- MVP: профиль владельца ----
 * mbcoreProfile → JSON {"display_name","actor","instance"};
 * mbcoreProfileSet → JSON {"status":"updated"} (PATCH /api/v1/profile,
 * display_name — непустая строка до 100 символов, иначе сервер отвечает 400).
 * При ошибке обе возвращают NULL и пишут текст ошибки в *out_err.
 */
char* mbcoreProfile(MbcoreClient* client, char** out_err);
char* mbcoreProfileSet(MbcoreClient* client, const char* display_name, char** out_err);

/* ---- AUTH-6: авторизация владельца ----
 * mbcoreLogin → JSON {"token","expires_at","profile"} (POST /auth/login без Bearer);
 * mbcoreLogout → JSON {"status":"updated"} (POST /auth/logout, текущий Bearer);
 * mbcoreChangePassword → JSON {"token","expires_at"} (POST /auth/change-password,
 * текущий Bearer; сервер отзывает все прежние сессии и выдаёт новый токен).
 * При ошибке возвращают NULL и пишут текст ошибки в *out_err.
 */
char* mbcoreLogin(MbcoreClient* client, const char* username, const char* password,
                  char** out_err);
char* mbcoreLogout(MbcoreClient* client, char** out_err);
char* mbcoreChangePassword(MbcoreClient* client, const char* old_password,
                           const char* new_password, char** out_err);

/* ---- MVP: загрузка файлов извне и статус задачи ----
 * mbcoreUpload → JSON {"id":"...","status":"..."} (ответ 202); data — сырые байты
 * файла длиной data_len (внутри допустим '\0').
 * mbcoreJobGet → JSON задачи: {"id","kind","status","progress","log":[...],"result","error"}
 * (result — объект/массив как есть или строка; error/result опускаются, когда пустые).
 * При ошибке обе возвращают NULL и пишут текст ошибки в *out_err.
 */
char* mbcoreUpload(MbcoreClient* client, const char* filename, const char* data,
                   size_t data_len, char** out_err);
char* mbcoreJobGet(MbcoreClient* client, const char* job_id, char** out_err);

/* ---- Офлайн-менеджер ----
 * OfflineManager создаётся на лету в каталоге dir (квота — MBCORE_OFFLINE_DEFAULT_QUOTA_BYTES).
 * Возвращают JSON (освобождается mbFree()): download — объект трека, list/remove —
 * {"items":[...]}. При ошибке возвращают NULL и пишут текст ошибки в *out_err.
 */
#define MBCORE_OFFLINE_DEFAULT_QUOTA_BYTES (2LL * 1024 * 1024 * 1024) /* 2 GiB */

char* mbcoreOfflineDownload(MbcoreClient* client, const char* track_id, const char* title,
                            const char* artist, const char* album, const char* stream_url,
                            const char* dir, char** out_err);
char* mbcoreOfflineList(MbcoreClient* client, const char* dir, char** out_err);
char* mbcoreOfflineRemove(MbcoreClient* client, const char* dir, const char* track_id,
                          char** out_err);

/* ---- PLUG-10: плагины v4 — лента, меню и действия ----
 * Возвращают JSON-ответ сервера (освобождается mbFree()):
 *   mbcoreFeed        → {"sections":[...]} (GET /api/v1/feed);
 *   mbcoreTrackMenu   → {"items":[...]}   (GET /api/v1/tracks/{id}/menu);
 *   mbcoreProfileMenu → {"items":[...]}   (GET /api/v1/plugins/menu/profile);
 *   mbcoreServerMenu  → {"items":[...]}   (GET /api/v1/plugins/menu/server);
 *   mbcorePluginAction → ответ плагина {"toast":...}/{"navigate":...}/{}
 *                        (POST /api/v1/plugins/{plugin_id}/actions/{action_id};
 *                        payload_json — JSON-объект тела, NULL/пусто = {}).
 * При ошибке (в т.ч. 404 unknown_action) возвращают NULL и пишут текст ошибки в *out_err.
 */
char* mbcoreFeed(MbcoreClient* client, char** out_err);
char* mbcoreTrackMenu(MbcoreClient* client, int64_t track_id, char** out_err);
char* mbcoreProfileMenu(MbcoreClient* client, char** out_err);
char* mbcoreServerMenu(MbcoreClient* client, char** out_err);
char* mbcorePluginAction(MbcoreClient* client, const char* plugin_id, const char* action_id,
                         const char* payload_json, char** out_err);

void mbFree(char* ptr);
const char* mbcoreVersion(void);

#ifdef __cplusplus
/* Рекомендации от аддонов: {"items":[{"source","track","artist","reason","actions"}]} */
char* mbcoreRecommendations(MbcoreClient* client, int64_t track_id, int limit, char** out_err);

/* ---- U2/U3/U4/U7: избранное-кэш, рекомендации-по-библиотеке, обложки, scrobble ----
 * U2: mbcoreFavoritesCached — кэш избранного (fetch при первом вызове);
 *     mbcoreFavoriteToggle — оптимистичный toggle с откатом при ошибке сервера;
 *     mbcoreIsFavorite — чтение состояния из кэша (без сетевого запроса).
 * U3: mbcoreRecommendationsForLibrary — seed = первый трек библиотеки (в mbcore).
 * U4: mbcoreArtworkFetch — GET /api/v1/artwork/{id} с Bearer и дисковым кэшем.
 * U7: mbcoreScrobble — POST /tracks/{id}/scrobble (event: play|complete).
 * Все возвращают JSON (mbFree) либо NULL + out_err.
 */
char* mbcoreFavoritesCached(MbcoreClient* client, char** out_err);
char* mbcoreFavoriteToggle(MbcoreClient* client, const char* kind, const char* item_id, int on,
                           char** out_err);
int mbcoreIsFavorite(MbcoreClient* client, const char* kind, const char* item_id,
                     int* out_is_favorite, char** out_err);
char* mbcoreRecommendationsForLibrary(MbcoreClient* client, int limit, char** out_err);
char* mbcoreArtworkFetch(MbcoreClient* client, const char* artwork_id, const char* cache_dir,
                         char** out_err);
char* mbcoreScrobble(MbcoreClient* client, int64_t track_id, const char* event,
                     double position, double duration, char** out_err);

/* ---- Очередь воспроизведения (next/previous), тексты, паки, квоты ----
 * Очередь — клиентское состояние MBCore::Queue (mbcoreQueueSetTracks наполняет,
 * mbcoreQueueCurrent/Next/Previous возвращают Track JSON или "null", когда
 * трека нет; mbcoreQueueSetShuffle включает/выключает shuffle — обёртка
 * Queue::setShuffle, current не меняет; mbcoreQueueUpcoming возвращает
 * {"items":[Track…]} — треки после current в порядке воспроизведения, current
 * не меняет; mbcoreQueueInsertNext (API-2) вставляет трек после текущего —
 * {"count":N}, при пустой очереди setTracks({track})). mbcoreLyrics/Packs/Quotas —
 * GET-пасsthrough соответствующих эндпоинтов ({plain,synced,source} /
 * {items:[...]} / {items:[{actor,max_bytes}]}).
 * Ошибки — NULL + out_err; строки освобождаются mbFree().
 */
char* mbcoreQueueSetTracks(MbcoreClient* client, const char* tracks_json, char** out_err);
char* mbcoreQueueInsertNext(MbcoreClient* client, const char* track_json, char** out_err);
char* mbcoreQueueCurrent(MbcoreClient* client, char** out_err);
char* mbcoreQueueNext(MbcoreClient* client, char** out_err);
char* mbcoreQueuePrevious(MbcoreClient* client, char** out_err);
char* mbcoreQueueSetShuffle(MbcoreClient* client, int on, char** out_err);
char* mbcoreQueueUpcoming(MbcoreClient* client, char** out_err);
char* mbcoreLyrics(MbcoreClient* client, int64_t track_id, char** out_err);
char* mbcorePacks(MbcoreClient* client, char** out_err);
char* mbcoreQuotas(MbcoreClient* client, char** out_err);
}
#endif

#endif /* MBCORE_CAPI_H */

