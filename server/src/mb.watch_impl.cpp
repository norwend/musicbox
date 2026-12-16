/* mb.watch_impl.cpp — inotify-воркер: рекурсивные watch, дебаунс 1 с, автоскан. */
module;

#include <cerrno>
#include <poll.h>
#include <sys/inotify.h>
#include <unistd.h>

module mb.watch:impl;
import mb.watch;

import std;
import mb.db;
import mb.library;
import mb.events;

namespace {

constexpr std::uint32_t WATCH_MASK = IN_CREATE | IN_MOVED_TO | IN_CLOSE_WRITE |
                                     IN_MOVED_FROM | IN_DELETE | IN_DELETE_SELF |
                                     IN_MOVE_SELF;

// inotify_event.name: C-строка, но event.len включает NUL и выравнивание
// до 8 байт — берём только до первого NUL.
std::string eventName(const inotify_event& event) {
    return std::string(event.name);
}

// wd → путь и обратный индекс (не даёт добавить каталог дважды); под мьютексом.
struct WatchMap {
    std::mutex mu;
    std::unordered_map<int, std::filesystem::path> wd_path;
    std::unordered_map<std::string, int> path_wd;
};

// Рекурсивно добавляет watch на каталог и все его подкаталоги.
void addTree(int fd, const std::filesystem::path& dir, WatchMap& map) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return;
    {
        std::lock_guard lock(map.mu);
        if (map.path_wd.contains(dir.string())) return;  // уже слушаем
    }
    const int wd = inotify_add_watch(fd, dir.c_str(), WATCH_MASK);
    if (wd < 0) return;
    {
        std::lock_guard lock(map.mu);
        map.wd_path[wd] = dir;
        map.path_wd[dir.string()] = wd;
    }
    for (std::filesystem::recursive_directory_iterator it(
             dir, std::filesystem::directory_options::skip_permission_denied, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); ++it) {
        if (it->is_directory(ec)) addTree(fd, it->path(), map);
        if (ec) break;
    }
}

// Вычитывает очередь событий; возвращает true, если было хотя бы одно релевантное.
bool drainEvents(int fd, WatchMap& map) {
    std::array<char, 65536> buffer;
    const ssize_t n = ::read(fd, buffer.data(), buffer.size());
    if (n <= 0) return false;
    bool seen = false;
    for (char* p = buffer.data(); p < buffer.data() + n;) {
        const auto& event = *reinterpret_cast<const inotify_event*>(p);
        p += sizeof(inotify_event) + event.len;
        if (event.mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF)) {
            // Watch снят ядром (каталог удалён/перемещён): убираем из карты,
            // повторно не добавляем до его появления вновь. IN_IGNORED пропускаем.
            std::lock_guard lock(map.mu);
            const auto it = map.wd_path.find(event.wd);
            if (it != map.wd_path.end()) {
                map.path_wd.erase(it->second.string());
                map.wd_path.erase(it);
            }
            continue;
        }
        seen = true;
        if ((event.mask & IN_ISDIR) && (event.mask & (IN_CREATE | IN_MOVED_TO))) {
            // Появился новый подкаталог: слушаем его рекурсивно.
            std::filesystem::path parent;
            {
                std::lock_guard lock(map.mu);
                const auto it = map.wd_path.find(event.wd);
                if (it != map.wd_path.end()) parent = it->second;
            }
            if (!parent.empty()) addTree(fd, parent / eventName(event), map);
        }
    }
    return seen;
}

}  // namespace

void Mb::startWatchWorker(Mb::Db& db, const std::vector<std::filesystem::path>& roots,
                          const std::filesystem::path& split_dir) {
    std::thread([&db, roots, split_dir]() {
        const int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (fd < 0) {
            std::cerr << "[error] watch: inotify_init1 failed\n";
            return;
        }
        WatchMap map;
        for (const auto& root : roots) addTree(fd, root, map);
        bool dirty = false;
        auto last_change = std::chrono::steady_clock::now();
        while (true) {
            pollfd descriptor{fd, POLLIN, 0};
            const int rc = ::poll(&descriptor, 1, 500);
            if (rc < 0) {
                if (errno == EINTR) continue;
                std::cerr << "[error] watch: poll failed\n";
                break;
            }
            if (rc > 0 && (descriptor.revents & POLLIN) && drainEvents(fd, map)) {
                dirty = true;
                last_change = std::chrono::steady_clock::now();
            }
            // Дебаунс 1 с: сканируем только после паузы в событиях.
            if (dirty && std::chrono::steady_clock::now() - last_change >=
                             std::chrono::seconds(1)) {
                dirty = false;
                try {
                    const Mb::ScanStats stats = Mb::scan(db, roots, split_dir);
                    // PLUG-2: library.scan_done — завершён скан по watch.
                    std::string data = "{\"added\":" + std::to_string(stats.added) +
                                       ",\"skipped\":" + std::to_string(stats.skipped) +
                                       ",\"failed\":" + std::to_string(stats.failed) + "}";
                    Mb::EventBus::instance().publish("library.scan_done", data);
                    std::println(std::cerr,
                                 "[watch] scan: {} files, {} added, {} skipped, {} failed",
                                 stats.files, stats.added, stats.skipped, stats.failed);
                } catch (const std::exception& e) {
                    std::cerr << "[watch] scan failed: " << e.what() << '\n';
                }
            }
        }
        ::close(fd);
    }).detach();
}
