/* mb.core.cppm — конфиг, аргументы командной строки, логирование. */
export module mb.core;

export import std;

export namespace mb {

inline constexpr std::string_view version = "0.1.0";

struct config {
    std::string host = "127.0.0.1";
    std::uint16_t port = 8080;
    std::string token = "musicbox-dev";
    std::filesystem::path data_dir = "data";
    std::vector<std::filesystem::path> library_roots{"library"};
    std::filesystem::path plugins_dir{"plugins"};
    bool auth_required = true;
};

void log_info(const std::string& msg) {
    std::cerr << "[info] " << msg << '\n';
}

void log_error(const std::string& msg) {
    std::cerr << "[error] " << msg << '\n';
}

void print_usage(const char* argv0) {
    std::cerr
        << "usage: " << argv0 << " [options]\n"
        << "  --host HOST        адрес (default 127.0.0.1)\n"
        << "  --port PORT        порт (default 8080)\n"
        << "  --data DIR         каталог данных (default data)\n"
        << "  --library DIR      корень библиотеки, можно повторять (default library)\n"
        << "  --plugins DIR      каталог аддонов .so (default plugins)\n"
        << "  --token TOKEN      bearer-токен (default musicbox-dev)\n"
        << "  --no-auth          отключить авторизацию (только для dev)\n";
}

config parse_args(int argc, char** argv) {
    config cfg;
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
        else if (arg == "--token") cfg.token = next("--token");
        else if (arg == "--no-auth") cfg.auth_required = false;
        else if (arg == "--help" || arg == "-h") { print_usage(argv[0]); std::exit(0); }
        else throw std::runtime_error("неизвестный аргумент: " + std::string(arg));
    }
    if (!custom_roots.empty()) cfg.library_roots = std::move(custom_roots);
    return cfg;
}

}  // namespace mb
