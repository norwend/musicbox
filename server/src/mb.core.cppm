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
    // ASYNC-3: размеры серверных пулов; 0 — авто
    // (API: max(4, cores*2), медиа: max(8, cores*4)).
    std::size_t threads{0};        // --threads N: потоков API-пула
    std::size_t media_threads{0};  // --media-threads M: потоков медиа-пула
    // Федерация (фаза 3): включается заданием --instance.
    bool federation_enabled{false};
    std::string instance_host;      // music.alice.example
    std::string actor_name{"me"};
    std::string public_url;         // https://music.alice.example
    std::string federation_public_key_pem;   // заполняется в main из data/federation
    std::string federation_private_key_pem;  // только для подписи исходящих
    bool auth_required = true;
    // AUTH-4/5: имя владельца для bootstrap-токена и CLI --username.
    // Окончательный default (--actor либо "musicbox") выставляет parseArgs.
    std::string username{"musicbox"};
    // AUTH-5: пароль владельца из CLI (--password); nullopt — флаг не задан.
    // В лог не печатается никогда.
    std::optional<std::string> password;
};

// --- файловый лог (LOG-1) ---
inline std::mutex log_mutex;
inline std::ofstream log_file;
inline std::filesystem::path log_path;
inline std::uint64_t log_max_bytes = 5 * 1024 * 1024;   // 5 MiB (в тестах — меньше)
inline std::uint64_t log_written = 0;

// Время в формате LOG: yyyy-MM-dd'T'HH:mm:ss.SSS±HH:MM (локальная TZ).
inline std::string logTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto whole_seconds = std::chrono::floor<std::chrono::seconds>(now);
    const auto zoned = std::chrono::zoned_time{std::chrono::current_zone(), whole_seconds};
    const auto millis =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    const auto offset_minutes =
        std::chrono::duration_cast<std::chrono::minutes>(zoned.get_info().offset).count();
    const auto abs_minutes = offset_minutes < 0 ? -offset_minutes : offset_minutes;
    return std::format("{:%Y-%m-%dT%H:%M:%S}", zoned) +
           std::format(".{:03d}", millis.count()) +
           std::format("{}{:02d}:{:02d}", offset_minutes < 0 ? '-' : '+', abs_minutes / 60,
                       abs_minutes % 60);
}

inline void setLogFile(const std::filesystem::path& path,
                       std::uint64_t max_bytes = 5 * 1024 * 1024) {
    std::lock_guard lock(log_mutex);
    if (log_file.is_open()) log_file.close();
    log_path = path;
    log_max_bytes = max_bytes;
    log_written = 0;
    log_file.open(log_path, std::ios::app);
    if (log_file) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(log_path, ec);
        if (!ec) log_written = static_cast<std::uint64_t>(size);
    }
}

inline void logToFile(const std::string& line) {
    std::lock_guard lock(log_mutex);
    if (log_path.empty()) return;
    if (log_written + line.size() > log_max_bytes) {
        if (log_file.is_open()) log_file.close();
        std::error_code ec;
        std::filesystem::rename(log_path, log_path.string() + ".1", ec);  // ошибку игнорируем
        log_file.open(log_path, std::ios::trunc);
        log_written = 0;
        if (!log_file) return;
    }
    if (!log_file.is_open()) {
        log_file.open(log_path, std::ios::app);
        if (!log_file) return;
    }
    log_file << line << '\n';
    log_file.flush();  // строка должна попасть на диск сразу (диагностика)
    log_written += line.size() + 1;
}

inline void logWarn(const std::string& msg) {
    std::cerr << "[warn] " << msg << '\n';
    logToFile(logTimestamp() + " [warn] " + msg);
}

inline void logInfo(const std::string& msg) {
    std::cerr << "[info] " << msg << '\n';
    logToFile(logTimestamp() + " [info] " + msg);
}

inline void logError(const std::string& msg) {
    std::cerr << "[error] " << msg << '\n';
    logToFile(logTimestamp() + " [error] " + msg);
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
        << "  --threads N        потоков API-пула (default max(4, cores*2))\n"
        << "  --media-threads M  потоков медиа-пула stream/preview (default max(8, cores*4))\n"
        << "  --instance HOST    включить федерацию: @actor@HOST (WebFinger/Actor/NodeInfo)\n"
        << "  --actor NAME       имя локального актора (default me)\n"
        << "  --public-url URL   публичный URL инстанса (default https://HOST)\n"
        << "  --token TOKEN      bearer-токен (default musicbox-dev)\n"
        << "  --username NAME    имя владельца (default: --actor или musicbox)\n"
        << "  --password PASS    пароль владельца (создать или обновить хэш)\n"
        << "  --no-auth          отключить авторизацию (только для dev)\n";
}

Config parseArgs(int argc, char** argv) {
    Config cfg;
    std::vector<std::filesystem::path> custom_roots;
    bool actor_given = false;
    bool username_given = false;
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
        else if (arg == "--threads") cfg.threads = static_cast<std::size_t>(std::stoul(next("--threads")));
        else if (arg == "--media-threads") cfg.media_threads = static_cast<std::size_t>(std::stoul(next("--media-threads")));
        else if (arg == "--instance") { cfg.instance_host = next("--instance"); cfg.federation_enabled = true; }
        else if (arg == "--actor") { cfg.actor_name = next("--actor"); actor_given = true; }
        else if (arg == "--public-url") cfg.public_url = next("--public-url");
        else if (arg == "--token") cfg.token = next("--token");
        else if (arg == "--username") { cfg.username = next("--username"); username_given = true; }
        else if (arg == "--password") cfg.password = next("--password");
        else if (arg == "--no-auth") cfg.auth_required = false;
        else if (arg == "--help" || arg == "-h") { printUsage(argv[0]); std::exit(0); }
        else throw std::runtime_error("неизвестный аргумент: " + std::string(arg));
    }
    if (!username_given) {
        // AUTH-5: --username по умолчанию = --actor, если его не задавали — musicbox.
        cfg.username = actor_given ? cfg.actor_name : "musicbox";
    }
    if (!custom_roots.empty()) cfg.library_roots = std::move(custom_roots);
    return cfg;
}

}  // namespace Mb
