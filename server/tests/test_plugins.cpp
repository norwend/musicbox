// mb-plugins-tests: PLUG-1…PLUG-8, PLUG-11 — манифест v4, доставка событий,
// feed/меню/действия, lastfm через события, отказ abi≠4.
//
// HTTP-сервер запускается в дочернем процессе (fork); тестовый аддон —
// отдельная SHARED-библиотека, управляемая sidecar-файлом <so>.json.

#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <fstream>
#include <string>

import std;
import mb.core;
import mb.db;
import mb.http;
import mb.jobs;
import mb.plugins;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                     \
    do {                                                                                \
        if (!(cond)) {                                                                  \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK " #cond " failed\n";  \
            ++g_failures;                                                               \
        }                                                                               \
    } while (false)

struct HttpResult {
    int status = 0;
    std::string body;
};

HttpResult request(int port, const std::string& method, const std::string& path,
                   const std::string& body = {}) {
    HttpResult result;
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return result;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        ::close(fd);
        return result;
    }
    std::string raw = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n";
    raw += "Connection: close\r\n";
    if (!body.empty() || method == "POST" || method == "PATCH") {
        raw += "Content-Type: application/json\r\n";
        raw += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    }
    raw += "\r\n";
    raw += body;
    std::size_t sent = 0;
    while (sent < raw.size()) {
        const auto n = ::send(fd, raw.data() + sent, raw.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) break;
        sent += static_cast<std::size_t>(n);
    }
    std::string response;
    char buffer[8192];
    for (;;) {
        const auto n = ::recv(fd, buffer, sizeof buffer, 0);
        if (n <= 0) break;
        response.append(buffer, static_cast<std::size_t>(n));
    }
    ::close(fd);
    const auto line_end = response.find("\r\n");
    if (line_end == std::string::npos) return result;
    const auto first = response.substr(0, line_end);
    const auto space = first.find(' ');
    if (space == std::string::npos || space + 3 >= first.size()) return result;
    try {
        result.status = std::stoi(first.substr(space + 1, 3));
    } catch (const std::exception&) {
        return result;
    }
    const auto body_start = response.find("\r\n\r\n");
    if (body_start != std::string::npos) result.body = response.substr(body_start + 4);
    return result;
}

int pickPort() {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 0;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        ::close(fd);
        return 0;
    }
    socklen_t len = sizeof addr;
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
    const int port = ntohs(addr.sin_port);
    ::close(fd);
    return port;
}

bool waitForServer(int port) {
    for (int attempt = 0; attempt < 100; ++attempt) {
        const auto health = request(port, "GET", "/api/v1/healthz");
        if (health.status == 200) return true;
        ::usleep(50 * 1000);
    }
    return false;
}

struct ChildServer {
    pid_t pid = -1;
    ~ChildServer() {
        if (pid > 0) {
            ::kill(pid, SIGTERM);
            int status = 0;
            ::waitpid(pid, &status, 0);
            pid = -1;
        }
    }
};

pid_t startServer(const Mb::Config& cfg, const std::filesystem::path& db_path,
                  const std::filesystem::path& plugins_dir,
                  const std::filesystem::path& log_path) {
    std::fflush(nullptr);
    const pid_t pid = ::fork();
    if (pid != 0) return pid;
    try {
        Mb::setLogFile(log_path);
        Mb::Db child_db(db_path);
        Mb::PluginHost plugins(child_db, plugins_dir);
        plugins.loadAll();
        Mb::JobStore jobs(child_db);
        Mb::runHttpServer(cfg, child_db, plugins, jobs);
    } catch (const std::exception& e) {
        std::cerr << "test plugins server fatal: " << e.what() << '\n';
    }
    std::_Exit(1);
}

// Мини-HTTP-заглушка last.fm: считает вызовы track.updateNowPlaying/track.scrobble/track.getSimilar.
class StubLastfm {
public:
    StubLastfm() {
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        CHECK(fd_ >= 0);
        int yes = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        CHECK(::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0);
        CHECK(::listen(fd_, 4) == 0);
        socklen_t len = sizeof addr;
        ::getsockname(fd_, reinterpret_cast<sockaddr*>(&addr), &len);
        port_ = ntohs(addr.sin_port);
        thread_ = std::thread([this] { serve(); });
    }
    StubLastfm(const StubLastfm&) = delete;
    StubLastfm& operator=(const StubLastfm&) = delete;
    ~StubLastfm() {
        stop_ = true;
        if (fd_ >= 0) {
            ::shutdown(fd_, SHUT_RDWR);
            ::close(fd_);
        }
        if (thread_.joinable()) thread_.join();
    }
    int port() const { return port_; }

    std::atomic<int> now_playing_calls{0};
    std::atomic<int> scrobble_calls{0};
    std::atomic<int> similar_calls{0};

private:
    void serve() {
        while (!stop_) {
            sockaddr_in peer{};
            socklen_t len = sizeof peer;
            const int conn = ::accept(fd_, reinterpret_cast<sockaddr*>(&peer), &len);
            if (conn < 0) continue;
            std::string raw;
            char buffer[4096];
            while (raw.find("\r\n\r\n") == std::string::npos) {
                const auto got = ::recv(conn, buffer, sizeof buffer, 0);
                if (got <= 0) break;
                raw.append(buffer, static_cast<std::size_t>(got));
            }
            std::string payload;
            if (raw.find("method=track.updateNowPlaying") != std::string::npos) {
                ++now_playing_calls;
                payload = R"({"nowplaying":{"artist":"Test Artist","track":"Alpha"}})";
            } else if (raw.find("method=track.scrobble") != std::string::npos) {
                ++scrobble_calls;
                payload = R"({"scrobbles":{"@attr":{"accepted":1,"ignored":0}}})";
            } else if (raw.find("method=track.getSimilar") != std::string::npos) {
                ++similar_calls;
                payload = R"({"similartracks":{"track":[
                    {"name":"Similar One","artist":{"name":"Similar Artist"}},
                    {"name":"Similar Two","artist":{"name":"Similar Artist"}}
                ]}})";
            } else {
                payload = R"({"error":3,"message":"unknown method"})";
            }
            std::string response = "HTTP/1.1 200 OK\r\n";
            response += "Content-Type: application/json\r\n";
            response += "Connection: close\r\n";
            response += "Content-Length: " + std::to_string(payload.size()) + "\r\n\r\n";
            response += payload;
            std::size_t sent = 0;
            while (sent < response.size()) {
                const auto n = ::send(conn, response.data() + sent, response.size() - sent,
                                      MSG_NOSIGNAL);
                if (n <= 0) break;
                sent += static_cast<std::size_t>(n);
            }
            ::close(conn);
        }
    }
    int fd_ = -1;
    int port_ = 0;
    std::thread thread_;
    std::atomic<bool> stop_{false};
};

std::string readFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return text;
}

bool containsFile(const std::filesystem::path& path, const std::string& needle) {
    return readFile(path).find(needle) != std::string::npos;
}

nlohmann::json makeManifest(const std::string& id,
                            const std::vector<std::string>& events,
                            const nlohmann::json& contributes,
                            int abi = 4) {
    nlohmann::json manifest;
    manifest["schema"] = 2;
    manifest["abi"] = abi;
    manifest["id"] = id;
    manifest["name"] = id;
    manifest["version"] = "0.1.0";
    manifest["events"] = events;
    manifest["contributes"] = contributes;
    manifest["formSchema"] = nlohmann::json::object();
    manifest["permissions"] = nlohmann::json::array();
    manifest["runtime"] = "shared";
    manifest["defaultEnabled"] = true;
    return manifest;
}

void writePlugin(const std::filesystem::path& source, const std::filesystem::path& dir,
                 const std::string& filename, const nlohmann::json& sidecar) {
    const auto dest = dir / filename;
    std::error_code ec;
    std::filesystem::copy_file(source, dest,
                               std::filesystem::copy_options::overwrite_existing, ec);
    CHECK(!ec);
    std::ofstream out(dest.string() + ".json");
    out << sidecar.dump();
}

std::vector<std::string> sectionIds(const nlohmann::json& feed) {
    std::vector<std::string> ids;
    if (!feed.contains("sections") || !feed["sections"].is_array()) return ids;
    for (const auto& section : feed["sections"]) {
        if (section.is_object() && section.contains("id") && section["id"].is_string()) {
            ids.push_back(section["id"].get<std::string>());
        }
    }
    return ids;
}

bool providerExists(const nlohmann::json& providers, const std::string& id) {
    if (!providers.contains("items") || !providers["items"].is_array()) return false;
    for (const auto& item : providers["items"]) {
        if (item.is_object() && item.value("id", "") == id) return true;
    }
    return false;
}

bool providersContains(const std::string& body, const std::string& id) {
    try {
        return providerExists(nlohmann::json::parse(body), id);
    } catch (const std::exception&) {
        return false;
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::filesystem::path addon = argc > 1 ? argv[1] : "libmb-test-plugin-v4.so";
    const std::filesystem::path lastfm = argc > 2 ? argv[2] : "liblastfm_addon.so";
    if (!std::filesystem::exists(addon)) {
        std::cerr << "test addon not found: " << addon << '\n';
        return 2;
    }
    if (!std::filesystem::exists(lastfm)) {
        std::cerr << "lastfm addon not found: " << lastfm << '\n';
        return 2;
    }

    std::error_code ec;
    auto dir = std::filesystem::temp_directory_path(ec);
    if (ec) dir = std::filesystem::current_path();
    dir /= "mb-plugins-tests-" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::remove_all(dir, ec);
    const auto plugins_dir = dir / "plugins";
    std::filesystem::create_directories(plugins_dir, ec);
    const auto db_path = dir / "plugins.sqlite";
    const auto log_path = dir / "server.log";

    StubLastfm stub;

    const auto alpha_events = dir / "alpha.events";
    const auto beta_events = dir / "beta.events";
    const auto slow_events = dir / "slow.events";

    nlohmann::json all_points;
    all_points["feed"] = true;
    all_points["trackMenu"] = true;
    all_points["profileMenu"] = true;
    all_points["serverMenu"] = true;

    {
        nlohmann::json sidecar;
        sidecar["manifest"] = makeManifest(
            "org.musicbox.test.alpha", {"track.liked", "provider.enabled", "provider.disabled"},
            all_points);
        sidecar["feedJson"] = "";
        sidecar["trackMenuJson"] =
            R"({"items":[{"id":"alpha-menu","title":"Alpha menu","symbol":"star","action_id":"ping"}]})";
        sidecar["profileMenuJson"] =
            R"({"items":[{"id":"alpha-profile","title":"Alpha profile","symbol":"person","action_id":"profile"}]})";
        sidecar["serverMenuJson"] =
            R"({"items":[{"id":"alpha-server","title":"Alpha server","symbol":"server.rack","action_id":"server"}]})";
        sidecar["actions"] = nlohmann::json::object();
        sidecar["actions"]["ping"] = R"({"toast":"alpha pong"})";
        sidecar["actions"]["profile"] = R"({"toast":"alpha profile done"})";
        sidecar["eventLog"] = alpha_events.string();
        writePlugin(addon, plugins_dir, "alpha.so", sidecar);
    }
    {
        nlohmann::json sidecar;
        sidecar["manifest"] = makeManifest("org.musicbox.test.beta", {"listen.play"}, all_points);
        sidecar["feedJson"] =
            R"({"title":"Beta section","items":[
                {"type":"track","id":"beta-t1","title":"Beta Track","artist":"Beta Artist","extra":"why","artwork_url":null},
                {"type":"weird","id":"ignored"},
                {"type":"text","text":"Beta text","extra":null}
            ]})";
        sidecar["trackMenuJson"] =
            R"({"items":[{"id":"beta-menu","title":"Beta menu","symbol":"ellipsis.circle","action_id":"ping"}]})";
        sidecar["eventLog"] = beta_events.string();
        writePlugin(addon, plugins_dir, "beta.so", sidecar);
    }
    {
        nlohmann::json sidecar;
        sidecar["manifest"] =
            makeManifest("org.musicbox.test.slow", {"track.liked"}, nlohmann::json::object());
        sidecar["sleepMs"] = 1100;
        sidecar["eventLog"] = slow_events.string();
        writePlugin(addon, plugins_dir, "slow.so", sidecar);
    }
    {
        nlohmann::json sidecar;
        sidecar["manifest"] = makeManifest("org.musicbox.test.old", {}, nlohmann::json::object(), 3);
        writePlugin(addon, plugins_dir, "old.so", sidecar);
    }
    {
        nlohmann::json sidecar;
        nlohmann::json manifest =
            makeManifest("org.musicbox.test.oldschema", {}, nlohmann::json::object());
        manifest["schema"] = 1;
        sidecar["manifest"] = manifest;
        writePlugin(addon, plugins_dir, "oldschema.so", sidecar);
    }
    // lastfm — настоящий модульный пример, собранный как тестовая зависимость.
    std::filesystem::copy_file(lastfm, plugins_dir / "org.musicbox.lastfm.so",
                               std::filesystem::copy_options::overwrite_existing, ec);
    CHECK(!ec);

    Mb::Config cfg;
    cfg.host = "127.0.0.1";
    cfg.port = static_cast<std::uint16_t>(pickPort());
    cfg.auth_required = false;
    cfg.data_dir = dir / "data";
    cfg.plugins_dir = plugins_dir;
    std::filesystem::create_directories(cfg.data_dir, ec);

    std::int64_t track_id = 0;
    {
        Mb::Db database(db_path);
        const auto artist = database.getOrCreateArtist("Test Artist");
        const auto album = database.getOrCreateAlbum(artist, "Test Album", 2020, "");
        track_id = database.insertTrack(album, artist, "Alpha", 1, 100, "flac",
                                        "/tmp/test-alpha.flac", "local", 1);
        database.recordPlay(track_id, 0);
        database.setPluginEnabled("org.musicbox.lastfm", true);
        nlohmann::json config;
        config["endpoint"] = "http://127.0.0.1:" + std::to_string(stub.port());
        config["api_key"] = "test-key";
        config["api_secret"] = "test-secret";
        config["session"] = "test-session";
        database.setPluginConfig("org.musicbox.lastfm", config.dump());
    }

    ChildServer server;
    server.pid = startServer(cfg, db_path, plugins_dir, log_path);
    CHECK(server.pid > 0);
    if (!waitForServer(cfg.port)) {
        std::cerr << "plugins test server did not start\n";
        std::cerr << readFile(log_path) << '\n';
        std::filesystem::remove_all(dir, ec);
        return 1;
    }

    const int port = cfg.port;

    // PLUG-1: манифест v4 загружен, старый abi — отказ с логом.
    const auto providers = request(port, "GET", "/api/v1/providers");
    CHECK(providers.status == 200);
    CHECK(providersContains(providers.body, "org.musicbox.test.alpha"));
    CHECK(providersContains(providers.body, "org.musicbox.test.beta"));
    CHECK(providersContains(providers.body, "org.musicbox.test.slow"));
    CHECK(providersContains(providers.body, "org.musicbox.lastfm"));
    CHECK(!providersContains(providers.body, "org.musicbox.test.old"));
    CHECK(!providersContains(providers.body, "org.musicbox.test.oldschema"));
    {
        const auto log = readFile(log_path);
        CHECK(log.find("plugins: org.musicbox.test.old abi 3 unsupported (need 4)") !=
              std::string::npos);
        CHECK(log.find("plugins: org.musicbox.test.oldschema schema 1 unsupported (need 2)") !=
              std::string::npos);
    }
    {
        const auto document = nlohmann::json::parse(providers.body);
        bool alpha_feed_capability = false;
        for (const auto& item : document["items"]) {
            if (item.value("id", "") != "org.musicbox.test.alpha") continue;
            for (const auto& capability : item["capabilities"]) {
                if (capability.is_string() && capability.get<std::string>() == "feed") {
                    alpha_feed_capability = true;
                }
            }
        }
        CHECK(alpha_feed_capability);
    }
    // capability-фильтр работает по производному информационному массиву.
    const auto feed_providers = request(port, "GET", "/api/v1/providers?capability=feed");
    CHECK(providersContains(feed_providers.body, "org.musicbox.test.beta"));
    CHECK(!providersContains(feed_providers.body, "org.musicbox.test.slow"));

    // PLUG-5/PLUG-6: меню трека/профиля/сервера.
    const auto menu = request(port, "GET",
                              "/api/v1/tracks/" + std::to_string(track_id) + "/menu");
    CHECK(menu.status == 200);
    CHECK(menu.body.find("\"plugin\":\"org.musicbox.test.alpha\"") != std::string::npos);
    CHECK(menu.body.find("\"plugin\":\"org.musicbox.test.beta\"") != std::string::npos);
    CHECK(menu.body.find("\"action_id\":\"ping\"") != std::string::npos);
    CHECK(menu.body.find("alpha-menu") < menu.body.find("beta-menu"));
    const auto profile_menu = request(port, "GET", "/api/v1/plugins/menu/profile");
    CHECK(profile_menu.status == 200);
    CHECK(profile_menu.body.find("alpha-profile") != std::string::npos);
    const auto server_menu = request(port, "GET", "/api/v1/plugins/menu/server");
    CHECK(server_menu.status == 200);
    CHECK(server_menu.body.find("alpha-server") != std::string::npos);

    // PLUG-5-2: действие → toast; неизвестное действие/плагин → 404 unknown_action.
    const auto action = request(
        port, "POST", "/api/v1/plugins/org.musicbox.test.alpha/actions/ping",
        nlohmann::json{{"track", {{"id", track_id}, {"title", "Alpha"}}}}.dump());
    CHECK(action.status == 200);
    CHECK(action.body.find("\"toast\":\"alpha pong\"") != std::string::npos);
    const auto unknown_action =
        request(port, "POST", "/api/v1/plugins/org.musicbox.test.alpha/actions/missing", "{}");
    CHECK(unknown_action.status == 404);
    CHECK(unknown_action.body.find("\"error\":\"unknown_action\"") != std::string::npos);
    const auto unknown_plugin =
        request(port, "POST", "/api/v1/plugins/org.musicbox.test.nope/actions/ping", "{}");
    CHECK(unknown_plugin.status == 404);
    CHECK(unknown_plugin.body.find("\"error\":\"unknown_action\"") != std::string::npos);

    // PLUG-4: /feed до событий: recent → plugin:beta; ядровой recommendations нет.
    {
        const auto feed = request(port, "GET", "/api/v1/feed");
        CHECK(feed.status == 200);
        const auto document = nlohmann::json::parse(feed.body);
        const auto ids = sectionIds(document);
        CHECK((ids == std::vector<std::string>{"recent",
                                               "plugin:org.musicbox.test.beta"}));
        CHECK(feed.body.find("Beta Track") != std::string::npos);
        CHECK(feed.body.find("\"type\":\"weird\"") == std::string::npos);
        CHECK(feed.body.find("\"type\":\"text\"") != std::string::npos);
        CHECK(feed.body.find("\"id\":\"recommendations\"") == std::string::npos);
        CHECK(feed.body.find("\"id\":\"recent\"") <
              feed.body.find("\"id\":\"plugin:org.musicbox.test.beta\""));
        CHECK(containsFile(log_path,
                           "plugins: org.musicbox.test.beta feed: skip unknown item type 'weird'"));
    }

    // PLUG-2/PLUG-3: track.liked доходит только подписчикам; медленный — лог, не падение.
    const auto favorite =
        request(port, "POST", "/api/v1/tracks/" + std::to_string(track_id) + "/favorite");
    CHECK(favorite.status == 204);
    CHECK(containsFile(alpha_events, "track.liked"));
    CHECK(containsFile(slow_events, "track.liked"));
    CHECK(readFile(beta_events).find("track.liked") == std::string::npos);
    CHECK(containsFile(log_path,
                       "plugins: org.musicbox.test.slow event track.liked slow"));

    // PLUG-2/PLUG-8: scrobble play → listen.play; lastfm → updateNowPlaying, не scrobble.
    const auto scrobble = request(
        port, "POST", "/api/v1/tracks/" + std::to_string(track_id) + "/scrobble",
        nlohmann::json{{"event", "play"}, {"position", 0.0}, {"duration", 100.0}}.dump());
    CHECK(scrobble.status == 202);
    CHECK(scrobble.body.find("\"scrobbled\":true") != std::string::npos);
    {
        const auto document = nlohmann::json::parse(scrobble.body);
        bool has_lastfm = false;
        bool has_beta = false;
        for (const auto& provider : document["providers"]) {
            if (!provider.is_string()) continue;
            if (provider.get<std::string>() == "org.musicbox.lastfm") has_lastfm = true;
            if (provider.get<std::string>() == "org.musicbox.test.beta") has_beta = true;
        }
        CHECK(has_lastfm);
        CHECK(has_beta);
    }
    CHECK(containsFile(beta_events, "listen.play"));
    CHECK(readFile(alpha_events).find("listen.play") == std::string::npos);
    CHECK(stub.now_playing_calls.load() >= 1);
    CHECK(stub.scrobble_calls.load() == 0);

    // PLUG-4/PLUG-8: после listen.play у lastfm появляется seed → plugin:lastfm.
    {
        const auto feed = request(port, "GET", "/api/v1/feed");
        CHECK(feed.status == 200);
        const auto document = nlohmann::json::parse(feed.body);
        const auto ids = sectionIds(document);
        CHECK((ids == std::vector<std::string>{"recent",
                                               "plugin:org.musicbox.lastfm",
                                               "plugin:org.musicbox.test.beta"}));
        CHECK(feed.body.find("Рекомендации last.fm") != std::string::npos);
        CHECK(feed.body.find("Similar One") != std::string::npos);
        CHECK(feed.body.find("\"id\":\"recommendations\"") == std::string::npos);
        CHECK(stub.similar_calls.load() >= 1);
    }
    // Совместимость: /recommendations агрегирует карточки из feed-секций.
    {
        const auto recommendations =
            request(port, "GET", "/api/v1/recommendations?track_id=" +
                                     std::to_string(track_id) + "&limit=3");
        CHECK(recommendations.status == 200);
        CHECK(recommendations.body.find("\"source\":\"lastfm\"") != std::string::npos);
        CHECK(recommendations.body.find("Similar One") != std::string::npos);
    }

    // PLUG-2/PLUG-8: listen.complete → track.scrobble (один скроббл, без updateNowPlaying).
    const int now_playing_before = stub.now_playing_calls.load();
    const auto complete = request(
        port, "POST", "/api/v1/tracks/" + std::to_string(track_id) + "/scrobble",
        nlohmann::json{{"event", "complete"}, {"position", 100.0}, {"duration", 100.0}}.dump());
    CHECK(complete.status == 202);
    CHECK(stub.scrobble_calls.load() >= 1);
    CHECK(stub.now_playing_calls.load() == now_playing_before);

    // PLUG-2: provider.enabled/disabled.
    const auto disable =
        request(port, "PATCH", "/api/v1/providers/org.musicbox.test.beta", R"({"enabled":false})");
    CHECK(disable.status == 200);
    CHECK(containsFile(alpha_events, "provider.disabled"));
    const auto enable =
        request(port, "PATCH", "/api/v1/providers/org.musicbox.test.beta", R"({"enabled":true})");
    CHECK(enable.status == 200);
    CHECK(containsFile(alpha_events, "provider.enabled"));

    std::filesystem::remove_all(dir, ec);
    if (g_failures == 0) {
        std::cout << "mb-plugins-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mb-plugins-tests: " << g_failures << " check(s) failed\n";
    return 1;
}
