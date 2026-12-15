/* mb_harness.cpp — локальный тест-драйвер аддонов (часть SDK, ABI v4).
 *
 * Запуск: mb_harness <Addon.so> <tests.txt>
 * Формат tests.txt — строки, поля через TAB:
 *     <op>	<args JSON>	<ожидаемая подстрока>
 * Пустая третья колонка означает «ожидается пустой результат».
 *
 * Операции ABI v4: metadataSearch, metadataFetch, importSubmit, configure,
 * event, feed, trackMenu, profileMenu, serverMenu, action.
 * dlopen/dlsym в репозитории живут только здесь и в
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

    const MbPluginV2* p = entry();
    char* manifest = nullptr;
    int manifest_rc = p->manifest ? p->manifest(&manifest) : -1;
    std::printf("Addon: %s\n", manifest_rc == 0 && manifest ? manifest : "(no manifest)");
    if (manifest) std::free(manifest);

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
        if (op == "metadataSearch") rc = p->metadataSearch(args.c_str(), &out, &err);
        else if (op == "metadataFetch") rc = p->metadataFetch(args.c_str(), &out, &err);
        else if (op == "importSubmit") rc = p->importSubmit(args.c_str(), "", &out, &err);
        else if (op == "configure") rc = p->configure(args.c_str());
        else if (op == "event") {
            // args: "<type>" или "<type> <data_json>"; data по умолчанию "{}".
            const auto space = args.find(' ');
            const std::string type = args.substr(0, space);
            const std::string data = space == std::string::npos ? "{}" : args.substr(space + 1);
            rc = p->event(type.c_str(), data.c_str(), &err);
        }
        else if (op == "feed") rc = p->feed(args.c_str(), &out, &err);
        else if (op == "trackMenu") rc = p->trackMenu(args.c_str(), &out, &err);
        else if (op == "profileMenu") rc = p->profileMenu(&out, &err);
        else if (op == "serverMenu") rc = p->serverMenu(&out, &err);
        else if (op == "action") {
            // args: "<action_id>" или "<action_id> <payload_json>".
            const auto space = args.find(' ');
            const std::string action_id = args.substr(0, space);
            const std::string payload = space == std::string::npos ? "{}" : args.substr(space + 1);
            rc = p->action(action_id.c_str(), payload.c_str(), &out, &err);
        }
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

    p->shutdown();
    dlclose(handle);
    std::printf("%d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
