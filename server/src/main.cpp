/* main.cpp — точка входа musicbox-server. */
import std;
import mb.core;
import mb.db;
import mb.library;
import mb.http;
import mb.plugins;

int main(int argc, char** argv) {
    try {
        const mb::config cfg = mb::parse_args(argc, argv);
        std::filesystem::create_directories(cfg.data_dir);

        mb::db database(cfg.data_dir / "musicbox.db");
        const mb::scan_stats stats = mb::scan(database, cfg.library_roots);
        std::println(std::cerr, "[info] scan: {} files, {} added, {} skipped, {} failed",
                     stats.files, stats.added, stats.skipped, stats.failed);
        std::println(std::cerr, "[info] data dir: {}", cfg.data_dir.string());

        mb::plugin_host plugins(database, cfg.plugins_dir);
        plugins.load_all();
        std::println(std::cerr, "[info] plugins: {} loaded from {}", plugins.list().size(),
                     cfg.plugins_dir.string());

        mb::run_http_server(cfg, database, plugins);
    } catch (const std::exception& e) {
        std::cerr << "fatal: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
