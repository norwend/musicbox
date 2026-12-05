#ifndef MBCORE_BRIDGE_H
#define MBCORE_BRIDGE_H
/* Мост для Swift: C-API mbcore (core/include/mbcore/capi.h). */
#include "mbcore/capi.h"

/* Зеркало новых вызовов C-API (возвращают JSON напрямую или NULL + out_err): */
char* mbcoreTracks(MbcoreClient* client, char** out_err);                                  // {"items":[track...]}
char* mbcorePlaylists(MbcoreClient* client, char** out_err);                               // {"items":[playlist...]}
char* mbcoreProviders(MbcoreClient* client, char** out_err);                               // {"items":[provider...]}
char* mbcoreProviderSetEnabled(MbcoreClient* client, const char* provider_id, int enabled, char** out_err); // {"status":"updated"} или NULL+err
char* mbcoreFavorites(MbcoreClient* client, char** out_err);                                  // {"tracks":[...],"albums":[...],"playlists":[...]}
char* mbcoreFavoriteSet(MbcoreClient* client, const char* kind, const char* item_id, int on, char** out_err); // {"status":"updated"} или NULL+err; kind: "track"|"album"|"playlist"
char* mbcorePlaysRecent(MbcoreClient* client, int limit, char** out_err);                     // {"items":[{"track":{...},"played_at":"..."}]}
#endif
