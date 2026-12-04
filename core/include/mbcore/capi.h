/* mbcore/capi.h — C-API над mbcore для нативных клиентов (Swift/ObjC, JNI).
 *
 * Правила:
 *  - строки, возвращённые через char** (JSON, URL, ошибки), освобождаются mb_free();
 *  - коды возврата: MBCORE_OK = 0, иначе — см. MBCORE_ERR_*;
 *  - потокобезопасность: клиент не является потокобезопасным — один поток на клиент.
 */
#ifndef MBCORE_CAPI_H
#define MBCORE_CAPI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mbcore_client mbcore_client;

#define MBCORE_OK 0
#define MBCORE_ERR_INVALID_ARG 1
#define MBCORE_ERR_TRANSPORT 2
#define MBCORE_ERR_HTTP 3
#define MBCORE_ERR_INTERNAL 4

mbcore_client* mbcore_client_create(const char* base_url, const char* token);
void mbcore_client_destroy(mbcore_client* client);

/* JSON-ответы в формате API: {"items":[...]} для списков, объект — для album. */
int mbcore_albums(mbcore_client* client, const char* sort, char** out_json, char** out_err);
int mbcore_album(mbcore_client* client, int64_t album_id, char** out_json, char** out_err);
int mbcore_artists(mbcore_client* client, char** out_json, char** out_err);
int mbcore_search(mbcore_client* client, const char* query, char** out_json, char** out_err);
int mbcore_stream_url(mbcore_client* client, int64_t track_id, char** out_url, char** out_err);

void mb_free(char* ptr);
const char* mbcore_version(void);

#ifdef __cplusplus
}
#endif

#endif /* MBCORE_CAPI_H */
