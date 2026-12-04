/* mb.plugins.cppm — реестр аддонов: загрузка .so, enable/disable, вызовы capability.
 *
 * ABI аддонов — модуль mb.plugin (server/plugins/sdk/mb.plugin.cppm).
 * Реализация — mb.plugins_impl.cpp (dlopen/dlsym в implementation unit).
 */
export module mb.plugins;

export import std;
import mb.db;

export namespace mb {

struct plugin_info {
    std::string id;
    std::string name;
    std::string version;
    std::vector<std::string> capabilities;
    bool enabled = false;
    std::string status;  // "active" | "disabled" | "error"
    std::string manifest_json;
};

class plugin_host {
public:
    plugin_host(db& database, std::filesystem::path dir);
    ~plugin_host();
    plugin_host(const plugin_host&) = delete;
    plugin_host& operator=(const plugin_host&) = delete;

    void load_all();
    std::vector<plugin_info> list(const std::string& capability = {}) const;
    std::optional<plugin_info> get(const std::string& id) const;
    bool set_enabled(const std::string& id, bool enabled);
    std::expected<std::string, std::string> metadata_search(const std::string& id,
                                                            const std::string& query_json);

private:
    struct impl;
    std::unique_ptr<impl> impl_;
};

}  // namespace mb
