/* mb.core.cppm — конфиг, аргументы командной строки, логирование. */
export module mb.core;

export import std;

export namespace Mb {

// Экспортируемый API-идентификатор (NodeInfo software.version): исключение из
// правила UPPER_SNAKE (architecture.md §9), чтобы не менять публичный контракт.
inline constexpr std::string_view version = "0.1.0";

struct Config {
    std::string host = "127.0.0.1";
    std::uint16_t port = 8080;
    std::string token = "musicbox-dev";
    std::filesystem::path data_dir = "data";
    std::filesystem::path staging_dir;  // пусто → data_dir/staging
    std::vector<std::filesystem::path> library_roots{"library"};
    std::filesystem::path plugins_dir{"plugins"};
    std::filesystem::path packs_dir;  // пусто → data/packs
    bool watch_disabled{false};       // --no-watch: не следить за библиотекой (inotify)
    // Федерация (фаза 3): включается заданием --instance.
    bool federation_enabled{false};
    std::string instance_host;      // music.alice.example
    std::string actor_name{"me"};
    std::string public_url;         // https://music.alice.example
    std::string federation_public_key_pem;   // заполняется в main из data/federation
    std::string federation_private_key_pem;  // только для подписи исходящих
    bool auth_required = true;
};

void logInfo(const std::string& msg) {
    std::cerr << "[info] " << msg << '\n';
}

void logError(const std::string& msg) {
    std::cerr << "[error] " << msg << '\n';
}

void printUsage(const char* argv0) {
    std::cerr
        << "usage: " << argv0 << " [options]\n"
        << "  --host HOST        адрес (default 127.0.0.1)\n"
        << "  --port PORT        порт (default 8080)\n"
        << "  --data DIR         каталог данных (default data)\n"
        << "  --library DIR      корень библиотеки, можно повторять (default library)\n"
        << "  --plugins DIR      каталог аддонов .so (default plugins)\n"
        << "  --staging DIR      каталог импорта (default data/staging)\n"
        << "  --packs DIR        каталог клиентских паков (default data/packs)\n"
        << "  --no-watch         не запускать inotify-наблюдение библиотеки\n"
        << "  --instance HOST    включить федерацию: @actor@HOST (WebFinger/Actor/NodeInfo)\n"
        << "  --actor NAME       имя локального актора (default me)\n"
        << "  --public-url URL   публичный URL инстанса (default https://HOST)\n"
        << "  --token TOKEN      bearer-токен (default musicbox-dev)\n"
        << "  --no-auth          отключить авторизацию (только для dev)\n";
}

Config parseArgs(int argc, char** argv) {
    Config cfg;
    std::vector<std::filesystem::path> custom_roots;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        auto next = [&](const char* name) -> std::string {
            if (i + 1 >= argc) throw std::runtime_error(std::string(name) + ": нет значения");
            return argv[++i];
        };
        if (arg == "--host") cfg.host = next("--host");
        else if (arg == "--port") cfg.port = static_cast<std::uint16_t>(std::stoi(next("--port")));
        else if (arg == "--data") cfg.data_dir = next("--data");
        else if (arg == "--library") custom_roots.emplace_back(next("--library"));
        else if (arg == "--plugins") cfg.plugins_dir = next("--plugins");
        else if (arg == "--staging") cfg.staging_dir = next("--staging");
        else if (arg == "--packs") cfg.packs_dir = next("--packs");
        else if (arg == "--no-watch") cfg.watch_disabled = true;
        else if (arg == "--instance") { cfg.instance_host = next("--instance"); cfg.federation_enabled = true; }
        else if (arg == "--actor") cfg.actor_name = next("--actor");
        else if (arg == "--public-url") cfg.public_url = next("--public-url");
        else if (arg == "--token") cfg.token = next("--token");
        else if (arg == "--no-auth") cfg.auth_required = false;
        else if (arg == "--help" || arg == "-h") { printUsage(argv[0]); std::exit(0); }
        else throw std::runtime_error("неизвестный аргумент: " + std::string(arg));
    }
    if (!custom_roots.empty()) cfg.library_roots = std::move(custom_roots);
    return cfg;
}

}  // namespace Mb
