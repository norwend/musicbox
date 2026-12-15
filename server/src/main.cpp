/* main.cpp — точка входа musicbox-server. */
#include <nlohmann/json.hpp>

import std;
import mb.core;
import mb.db;
import mb.auth;
import mb.library;
import mb.http;
import mb.plugins;
import mb.federation;
import mb.delivery;
import mb.watch;
import mb.jobs;

int main(int argc, char** argv) {
    try {
        Mb::Config cfg = Mb::parseArgs(argc, argv);
        std::filesystem::create_directories(cfg.data_dir);
        // LOG-1: файловый лог с ротацией — data/logs/server.log (+ .1).
        std::filesystem::create_directories(cfg.data_dir / "logs");
        Mb::setLogFile(cfg.data_dir / "logs" / "server.log");
        if (cfg.staging_dir.empty()) cfg.staging_dir = cfg.data_dir / "staging";
        std::filesystem::create_directories(cfg.staging_dir);
        std::filesystem::create_directories(cfg.data_dir / "art");
        if (cfg.packs_dir.empty()) cfg.packs_dir = cfg.data_dir / "packs";
        if (cfg.federation_enabled && cfg.public_url.empty() && !cfg.instance_host.empty()) {
            cfg.public_url = "https://" + cfg.instance_host;
        }
        std::filesystem::create_directories(cfg.packs_dir);

        Mb::Db database(cfg.data_dir / "musicbox.db");

        // AUTH-5: --username/--password создают или обновляют владельца; без
        // пароля и без пользователя вход отключён (AUTH-4: login → 503). Пароль
        // в лог не печатаем никогда.
        if (!Mb::Auth::configureOwner(database, cfg)) {
            Mb::logWarn("auth: password not set; login disabled (restart with --password)");
        }

        // REMARK-3: при смене корней библиотеки (даже с той же --data) чистим
        // библиотечные таблицы; settings/служебные данные сохраняются.
        std::vector<std::filesystem::path> roots = cfg.library_roots;
        for (auto& r : roots) r = std::filesystem::weakly_canonical(r);
        std::ranges::sort(roots);
        nlohmann::json roots_array = nlohmann::json::array();
        for (const auto& root : roots) roots_array.push_back(root.string());
        const std::string roots_json = roots_array.dump();
        const auto previous_roots = database.setting("library.roots");
        if (!previous_roots) {
            // Первый запуск: фиксируем корни, сбрасывать нечего.
            database.setSetting("library.roots", roots_json);
        } else {
            bool same_roots = false;
            try {
                const auto parsed = nlohmann::json::parse(*previous_roots);
                same_roots = parsed.is_array() && parsed.size() == roots.size();
                if (same_roots) {
                    for (std::size_t i = 0; i < roots.size(); ++i) {
                        if (!parsed[i].is_string() ||
                            parsed[i].get<std::string>() != roots[i].string()) {
                            same_roots = false;
                            break;
                        }
                    }
                }
            } catch (const std::exception&) {
                same_roots = false;
            }
            if (!same_roots) {
                database.resetLibrary();
                database.setSetting("library.roots", roots_json);
                std::println(std::cerr, "[info] library roots changed: database reset");
            }
        }

        if (cfg.federation_enabled) {
            const auto identity = Mb::loadOrCreateIdentity(cfg.data_dir / "federation");
            cfg.federation_public_key_pem = identity.public_pem;
            cfg.federation_private_key_pem = identity.private_pem;
            Mb::startDeliveryWorker(database, cfg);
            std::println(std::cerr, "[info] federation: actor {}@{}",
                         cfg.actor_name, cfg.instance_host);
        }
        const Mb::ScanStats stats = Mb::scan(database, cfg.library_roots, cfg.data_dir / "split",
                                             "local", cfg.data_dir / "art");
        std::println(std::cerr, "[info] scan: {} files, {} added, {} skipped, {} failed",
                     stats.files, stats.added, stats.skipped, stats.failed);
        if (!cfg.watch_disabled) {
            Mb::startWatchWorker(database, cfg.library_roots, cfg.data_dir / "split");
            std::println(std::cerr, "[info] watch: library roots are being watched");
        }
        std::println(std::cerr, "[info] data dir: {} (staging: {})", cfg.data_dir.string(),
                     cfg.staging_dir.string());

        Mb::PluginHost plugins(database, cfg.plugins_dir);
        plugins.loadAll();
        std::println(std::cerr, "[info] plugins: {} loaded from {}", plugins.list().size(),
                     cfg.plugins_dir.string());

        Mb::JobStore jobs(database);
        Mb::runHttpServer(cfg, database, plugins, jobs);
    } catch (const std::exception& e) {
        std::cerr << "fatal: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
