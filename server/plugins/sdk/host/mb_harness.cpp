/* mb_harness.cpp — локальный тест-драйвер аддонов (часть SDK).
 *
 * Запуск: mb_harness <Addon.so> <tests.txt>
 * Формат tests.txt — строки, поля через TAB:
 *     <op>	<args JSON>	<ожидаемая подстрока>
 * Пустая третья колонка означает «ожидается пустой результат».
 *
 * Операции: metadataSearch, metadataFetch, importSubmit, configure, notify,
 * scrobble (ops v1). dlopen/dlsym в репозитории живут только здесь и в
 * server/src/mb.plugins_impl.cpp — аддоны точку входа не пишут (MB_PLUGIN).
 */
import mb.plugin;
import std;

#include <dlfcn.h>

namespace {

void logCb(MbCtxV1*, int level, const char* msg) {
    std::printf("  [log %d] %s\n", level, msg);
}

int jsonEmitCb(MbCtxV1*, const char* json) {
    std::printf("  [event] %s\n", json);
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc != 3) {
        std::cerr << "usage: mb_harness <Addon.so> <tests.txt>\n";
        return 2;
    }

    void* handle = dlopen(argv[1], RTLD_NOW);
    if (!handle) { std::cerr << "dlopen: " << dlerror() << "\n"; return 1; }
    auto* entry = reinterpret_cast<MbPluginEntryFn>(dlsym(handle, "mbPluginEntry"));
    if (!entry) { std::cerr << "dlsym: " << dlerror() << "\n"; return 1; }

    const MbPluginV1* p = entry();
    std::printf("Addon: %s\n", p->manifestJson());

    MbCtxV1 ctx{};
    ctx.log = logCb;
    ctx.jsonEmit = jsonEmitCb;
    ctx.httpGet = nullptr;  // юнит-харнесс без сети
    p->init(&ctx);

    int passed = 0, failed = 0;
    std::ifstream in(argv[2]);
    std::string line;
    int lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        if (line.empty() || line[0] == '#') continue;
        const auto t1 = line.find('\t');
        const auto t2 = (t1 == std::string::npos) ? std::string::npos : line.find('\t', t1 + 1);
        const std::string op = line.substr(0, t1);
        const std::string args = (t1 == std::string::npos) ? "" : line.substr(t1 + 1, (t2 == std::string::npos ? std::string::npos : t2 - t1 - 1));
        const std::string expect = (t2 == std::string::npos) ? "" : line.substr(t2 + 1);

        char* out = nullptr;
        char* err = nullptr;
        int rc = -1;
        if (op == "metadataSearch") rc = p->ops.metadataSearch(&ctx, args.c_str(), &out, &err);
        else if (op == "metadataFetch") rc = p->ops.metadataFetch(&ctx, args.c_str(), &out, &err);
        else if (op == "importSubmit") rc = p->ops.importSubmit(&ctx, args.c_str(), "", &out, &err);
        else if (op == "configure") rc = p->configure(&ctx, args.c_str());
        else if (op == "notify") rc = p->ops.notify(&ctx, args.c_str(), &err);
        else if (op == "scrobble") rc = p->ops.scrobble(&ctx, args.c_str(), &err);
        else { std::printf("  FAIL line %d: unknown op '%s'\n", lineno, op.c_str()); ++failed; continue; }

        const bool ok = (rc == 0) && ((expect.empty() && !out) || (out && std::strstr(out, expect.c_str())));
        std::printf("  %s line %d: %s\n", ok ? "PASS" : "FAIL", lineno, op.c_str());
        if (!ok) {
            std::printf("    rc=%d out=%s err=%s\n", rc, out ? out : "(null)", err ? err : "(none)");
            if (!expect.empty()) std::printf("    expected substring: %s\n", expect.c_str());
            ++failed;
        } else ++passed;
        std::free(out);
        if (err) std::free(err);
    }

    p->shutdown(&ctx);
    dlclose(handle);
    std::printf("%d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
