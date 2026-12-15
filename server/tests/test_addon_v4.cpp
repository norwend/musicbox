/* test_addon_v4.cpp — управляемый sidecar-файлом тестовый аддон ABI v4.
 *
 * Собирается как отдельная SHARED-библиотека (не модуль): это тестовый
 * инструмент юнит-теста mb-plugins-tests, не пример для авторов. Поведение и
 * манифест читаются из файла <so>.json, чтобы один и тот же .so можно было
 * скопировать под разными именами (alpha/beta/slow/old-abi).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

struct MbCtxV1 {
    void* user_data;
    int (*httpGet)(MbCtxV1*, const char*, const char*, char**, size_t*, int*, char**);
    int (*httpRequest)(MbCtxV1*, const char*, const char*, const char*, const char*, size_t, int,
                       char**, size_t*, int*, char**);
    void (*log)(MbCtxV1*, int, const char*);
    int (*jsonEmit)(MbCtxV1*, const char*);
    const char* (*getParam)(MbCtxV1*, const char*);
};

struct MbPluginV2 {
    int (*manifest)(char** out_json);
    int (*init)(MbCtxV1* ctx);
    int (*configure)(const char* config_json);
    void (*shutdown)(void);
    int (*metadataSearch)(const char* q, char** out, char** err);
    int (*metadataFetch)(const char* mbids, char** out, char** err);
    int (*importSubmit)(const char* params, const char* staging, char** out, char** err);
    int (*event)(const char* type, const char* data_json, char** err);
    int (*feed)(const char* query_json, char** out, char** err);
    int (*trackMenu)(const char* track_json, char** out, char** err);
    int (*profileMenu)(char** out, char** err);
    int (*serverMenu)(char** out, char** err);
    int (*action)(const char* action_id, const char* payload_json, char** out, char** err);
};

namespace {

std::mutex g_mu;

char* dupString(const std::string& value) {
    auto* buffer = static_cast<char*>(std::malloc(value.size() + 1));
    if (!buffer) return nullptr;
    std::memcpy(buffer, value.data(), value.size());
    buffer[value.size()] = '\0';
    return buffer;
}

std::string sidecarPath() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(&sidecarPath), &info) == 0 || !info.dli_fname) return {};
    return std::string(info.dli_fname) + ".json";
}

nlohmann::json loadSidecar() {
    const std::string path = sidecarPath();
    if (path.empty()) return nlohmann::json::object();
    std::ifstream in(path);
    if (!in) return nlohmann::json::object();
    try {
        nlohmann::json document;
        in >> document;
        return document;
    } catch (const std::exception&) {
        return nlohmann::json::object();
    }
}

int manifestCb(char** out_json) {
    if (!out_json) return -1;
    *out_json = nullptr;
    const auto sidecar = loadSidecar();
    if (!sidecar.contains("manifest") || !sidecar["manifest"].is_object()) return 0;
    const std::string text = sidecar["manifest"].dump();
    if (!text.empty()) *out_json = dupString(text);
    return 0;
}

int initCb(MbCtxV1* ctx) {
    (void)ctx;
    return 0;
}

int configureCb(const char* config_json) {
    (void)config_json;
    return 0;
}

void shutdownCb() {}

int metadataSearchCb(const char* q, char** out, char** err) {
    (void)q;
    (void)err;
    if (!out) return -1;
    *out = nullptr;
    const auto sidecar = loadSidecar();
    if (sidecar.contains("metadataSearchJson") && sidecar["metadataSearchJson"].is_string()) {
        const auto value = sidecar["metadataSearchJson"].get<std::string>();
        if (!value.empty()) *out = dupString(value);
    }
    return 0;
}

int metadataFetchCb(const char* mbids, char** out, char** err) {
    (void)mbids;
    (void)err;
    if (!out) return -1;
    *out = nullptr;
    const auto sidecar = loadSidecar();
    if (sidecar.contains("metadataFetchJson") && sidecar["metadataFetchJson"].is_string()) {
        const auto value = sidecar["metadataFetchJson"].get<std::string>();
        if (!value.empty()) *out = dupString(value);
    }
    return 0;
}

int importSubmitCb(const char* params, const char* staging, char** out, char** err) {
    (void)params;
    (void)staging;
    (void)err;
    if (!out) return -1;
    *out = nullptr;
    const auto sidecar = loadSidecar();
    if (sidecar.contains("importJson") && sidecar["importJson"].is_string()) {
        const auto value = sidecar["importJson"].get<std::string>();
        if (!value.empty()) *out = dupString(value);
    }
    return 0;
}

int eventCb(const char* type, const char* data_json, char** err) {
    (void)data_json;
    (void)err;
    const auto sidecar = loadSidecar();
    const std::string event_type = type ? type : "";
    if (sidecar.contains("sleepMs") && sidecar["sleepMs"].is_number_integer()) {
        const int sleep_ms = sidecar["sleepMs"].get<int>();
        if (sleep_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
    }
    if (sidecar.contains("eventLog") && sidecar["eventLog"].is_string()) {
        const auto path = sidecar["eventLog"].get<std::string>();
        std::lock_guard lock(g_mu);
        std::ofstream out(path, std::ios::app);
        if (out) {
            out << event_type << "\n";
            out.flush();
        }
    }
    return 0;
}

int feedCb(const char* query_json, char** out, char** err) {
    (void)query_json;
    (void)err;
    if (!out) return -1;
    *out = nullptr;
    const auto sidecar = loadSidecar();
    if (sidecar.contains("feedJson") && sidecar["feedJson"].is_string()) {
        const auto value = sidecar["feedJson"].get<std::string>();
        if (!value.empty()) *out = dupString(value);
    }
    return 0;
}

int trackMenuCb(const char* track_json, char** out, char** err) {
    (void)track_json;
    (void)err;
    if (!out) return -1;
    *out = nullptr;
    const auto sidecar = loadSidecar();
    if (sidecar.contains("trackMenuJson") && sidecar["trackMenuJson"].is_string()) {
        const auto value = sidecar["trackMenuJson"].get<std::string>();
        if (!value.empty()) *out = dupString(value);
    }
    return 0;
}

int profileMenuCb(char** out, char** err) {
    (void)err;
    if (!out) return -1;
    *out = nullptr;
    const auto sidecar = loadSidecar();
    if (sidecar.contains("profileMenuJson") && sidecar["profileMenuJson"].is_string()) {
        const auto value = sidecar["profileMenuJson"].get<std::string>();
        if (!value.empty()) *out = dupString(value);
    }
    return 0;
}

int serverMenuCb(char** out, char** err) {
    (void)err;
    if (!out) return -1;
    *out = nullptr;
    const auto sidecar = loadSidecar();
    if (sidecar.contains("serverMenuJson") && sidecar["serverMenuJson"].is_string()) {
        const auto value = sidecar["serverMenuJson"].get<std::string>();
        if (!value.empty()) *out = dupString(value);
    }
    return 0;
}

int actionCb(const char* action_id, const char* payload_json, char** out, char** err) {
    (void)payload_json;
    (void)err;
    if (!out) return -1;
    *out = nullptr;
    const std::string id = action_id ? action_id : "";
    const auto sidecar = loadSidecar();
    if (!sidecar.contains("actions") || !sidecar["actions"].is_object()) return 0;
    if (!sidecar["actions"].contains(id) || !sidecar["actions"][id].is_string()) return 0;
    const auto value = sidecar["actions"][id].get<std::string>();
    if (!value.empty()) *out = dupString(value);
    return 0;
}

const MbPluginV2 kVtable{manifestCb, initCb, configureCb, shutdownCb,
                         metadataSearchCb, metadataFetchCb, importSubmitCb,
                         eventCb, feedCb, trackMenuCb, profileMenuCb, serverMenuCb,
                         actionCb};

}  // namespace

extern "C" __attribute__((visibility("default"))) const MbPluginV2* mbPluginEntry(void) {
    return &kVtable;
}
