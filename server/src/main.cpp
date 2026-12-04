/* main.cpp — точка входа musicbox-server. */
import std;
import mb.core;
import mb.Db;
import mb.library;
import mb.http;
import mb.plugins;

int main(int argc, char** argv) {
    try {
        const Mb::Config cfg = Mb::parseArgs(argc, argv);
        std::filesystem::create_directories(cfg.data_dir);

        Mb::Db database(cfg.data_dir / "musicbox.Db");
        const Mb::ScanStats stats = Mb::scan(database, cfg.library_roots);
        std::println(std::cerr, "[info] scan: {} files, {} added, {} skipped, {} failed",
                     stats.files, stats.added, stats.skipped, stats.failed);
        std::println(std::cerr, "[info] data dir: {}", cfg.data_dir.string());

        Mb::PluginHost plugins(database, cfg.plugins_dir);
        plugins.loadAll();
        std::println(std::cerr, "[info] plugins: {} Loaded from {}", plugins.list().size(),
                     cfg.plugins_dir.string());

        Mb::runHttpServer(cfg, database, plugins);
    } catch (const std::exception& e) {
        std::cerr << "fatal: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
