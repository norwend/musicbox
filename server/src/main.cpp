/* main.cpp — точка входа musicbox-server. */
import std;
import mb.core;
import mb.db;
import mb.library;
import mb.http;
import mb.plugins;
import mb.jobs;

int main(int argc, char** argv) {
    try {
        const Mb::Config cfg = Mb::parseArgs(argc, argv);
        std::filesystem::create_directories(cfg.data_dir);

        Mb::Db database(cfg.data_dir / "musicbox.db");
        const Mb::ScanStats stats = Mb::scan(database, cfg.library_roots);
        std::println(std::cerr, "[info] scan: {} files, {} added, {} skipped, {} failed",
                     stats.files, stats.added, stats.skipped, stats.failed);
        std::println(std::cerr, "[info] data dir: {}", cfg.data_dir.string());

        Mb::PluginHost plugins(database, cfg.plugins_dir);
        plugins.loadAll();
        std::println(std::cerr, "[info] plugins: {} loaded from {}", plugins.list().size(),
                     cfg.plugins_dir.string());

        Mb::JobStore jobs;
        Mb::runHttpServer(cfg, database, plugins, jobs);
    } catch (const std::exception& e) {
        std::cerr << "fatal: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
