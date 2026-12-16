#ifndef MBCORE_BRIDGE_H
#define MBCORE_BRIDGE_H
/* Мост для Swift: C-API mbcore (core/include/mbcore/capi.h). */
#include "mbcore/capi.h"

/* Зеркало новых вызовов C-API (возвращают JSON напрямую или NULL + out_err): */
char* mbcoreTracks(MbcoreClient* client, char** out_err);                                  // {"items":[track...]}
char* mbcorePlaylists(MbcoreClient* client, char** out_err);                               // {"items":[playlist...]}
char* mbcorePlaylistDetail(MbcoreClient* client, const char* playlist_id, char** out_err); // плейлист с "items":[Track...] или NULL+err (API-1)
char* mbcorePlaylistCreate(MbcoreClient* client, const char* name, const char* description, char** out_err); // JSON плейлиста или NULL+err (API-4)
char* mbcorePlaylistAddTrack(MbcoreClient* client, const char* playlist_id, const char* track_id, char** out_err); // {"status":"updated"} или NULL+err (API-5)
char* mbcorePlaylistRemoveTrack(MbcoreClient* client, const char* playlist_id, const char* track_id, char** out_err); // {"status":"updated"} или NULL+err (API-5)
char* mbcoreProviders(MbcoreClient* client, char** out_err);                               // {"items":[provider...]}
char* mbcoreProviderSetEnabled(MbcoreClient* client, const char* provider_id, int enabled, char** out_err); // {"status":"updated"} или NULL+err
char* mbcoreFavorites(MbcoreClient* client, char** out_err);                                  // {"tracks":[...],"albums":[...],"playlists":[...]}
char* mbcoreFavoriteSet(MbcoreClient* client, const char* kind, const char* item_id, int on, char** out_err); // {"status":"updated"} или NULL+err; kind: "track"|"album"|"playlist"
char* mbcorePlaysRecent(MbcoreClient* client, int limit, char** out_err);                     // {"items":[{"track":{...},"played_at":"..."}]}
char* mbcoreUpload(MbcoreClient* client, const char* filename, const char* data, size_t data_len, char** out_err); // {"id","status"} или NULL+err; data — сырые байты, '\0' внутри допустим
char* mbcoreJobGet(MbcoreClient* client, const char* job_id, char** out_err);                   // полный JSON задачи {id,kind,status,progress,log[],result,error}
char* mbcoreRecommendations(MbcoreClient* client, int64_t track_id, int limit, char** out_err); // {"items":[{"source","track","artist","reason","actions"}]}
char* mbcoreProfile(MbcoreClient* client, char** out_err);                                 // {"display_name","actor","instance"}
char* mbcoreProfileSet(MbcoreClient* client, const char* display_name, char** out_err);    // {"status":"updated"} или NULL+err

/* U2/U3/U4/U7 (в capi.h объявлены внутри extern "C" для C++ — зеркалим для Swift): */
char* mbcoreFavoritesCached(MbcoreClient* client, char** out_err);                          // {"tracks":[...],"albums":[...],"playlists":[...]} из кэша
char* mbcoreFavoriteToggle(MbcoreClient* client, const char* kind, const char* item_id, int on, char** out_err); // {"status":"updated"} или NULL+err; оптимистичный toggle с откатом
int mbcoreIsFavorite(MbcoreClient* client, const char* kind, const char* item_id, int* out_is_favorite, char** out_err); // 0/1 без сетевого запроса
char* mbcoreRecommendationsForLibrary(MbcoreClient* client, int limit, char** out_err);    // {"items":[{"source","track","artist","reason","actions"}]}
char* mbcoreArtworkFetch(MbcoreClient* client, const char* artwork_id, const char* cache_dir, char** out_err); // {"path","cached"} — диск с кэшем, Bearer внутри mbcore
char* mbcoreScrobble(MbcoreClient* client, int64_t track_id, const char* event, double position, double duration, char** out_err); // {"scrobbled","providers","errors"} или NULL+err

/* PLUG-10: плагины v4 — лента, меню, действия (JSON или NULL+err): */
char* mbcoreFeed(MbcoreClient* client, char** out_err);                                     // {"sections":[...]}
char* mbcoreTrackMenu(MbcoreClient* client, int64_t track_id, char** out_err);              // {"items":[...]}
char* mbcoreProfileMenu(MbcoreClient* client, char** out_err);                              // {"items":[...]}
char* mbcoreServerMenu(MbcoreClient* client, char** out_err);                               // {"items":[...]}
char* mbcorePluginAction(MbcoreClient* client, const char* plugin_id, const char* action_id, const char* payload_json, char** out_err); // {"toast":...}/{"navigate":...}/{} или NULL+err

/* Очередь (next/previous), тексты, паки, квоты (capi.h, extern "C"): */
char* mbcoreQueueSetTracks(MbcoreClient* client, const char* tracks_json, char** out_err); // {"count":N}; tracks_json — массив Track
char* mbcoreQueueInsertNext(MbcoreClient* client, const char* track_json, char** out_err); // {"count":N}; вставить трек после текущего (API-2)
char* mbcoreQueueCurrent(MbcoreClient* client, char** out_err);                              // Track JSON или литерал "null"
char* mbcoreQueueNext(MbcoreClient* client, char** out_err);                                 // Track JSON или "null"; делает его текущим
char* mbcoreQueuePrevious(MbcoreClient* client, char** out_err);                             // Track JSON или "null"
char* mbcoreQueueSetShuffle(MbcoreClient* client, int on, char** out_err);                  // {"status":"updated"} или NULL+err
char* mbcoreQueueUpcoming(MbcoreClient* client, char** out_err);                            // {"items":[Track...]} — треки после current в порядке воспроизведения
char* mbcoreLyrics(MbcoreClient* client, int64_t track_id, char** out_err);                  // {"plain","synced","source"}
char* mbcorePacks(MbcoreClient* client, char** out_err);                                     // {"items":[...]}
char* mbcoreQuotas(MbcoreClient* client, char** out_err);                                    // {"items":[{"actor","max_bytes"}]}
#endif
