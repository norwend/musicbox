/* mb.plugins.cppm — реестр аддонов: загрузка .so, enable/disable, вызовы capability.
 *
 * ABI аддонов — модуль mb.plugin (server/plugins/sdk/mb.plugin.cppm).
 * Реализация — mb.plugins_impl.cpp (dlopen/dlsym в implementation unit).
 */
export module mb.plugins;

export import std;
import mb.db;

export namespace Mb {

struct PluginInfo {
    std::string id;
    std::string name;
    std::string version;
    std::vector<std::string> capabilities;
    bool enabled = false;
    std::string status;  // "active" | "crashed" | "disabled"
    std::string manifestJson;
    std::string formSchema;  // JSON Schema для динамической конфиг-формы (манифест formSchema)
};

class PluginHost {
public:
    PluginHost(Db& database, std::filesystem::path dir);
    ~PluginHost();
    PluginHost(const PluginHost&) = delete;
    PluginHost& operator=(const PluginHost&) = delete;

    void loadAll();
    std::vector<PluginInfo> list(const std::string& capability = {}) const;
    std::optional<PluginInfo> get(const std::string& id) const;
    // Конфиг аддона из БД (JSON-строка); nullopt — аддон не найден.
    std::optional<std::string> getConfig(const std::string& id) const;
    // Устанавливает конфиг: применяет через configure (если инициализирован) и
    // сохраняет в БД. Ошибка в expected — конфиг отвергнут аддоном (не сохранён).
    std::expected<bool, std::string> setConfig(const std::string& id, const std::string& json);
    std::expected<std::string, std::string> metadataFetch(const std::string& id,
                                                           const std::string& mbids_json);
    bool setEnabled(const std::string& id, bool enabled);
    std::expected<std::string, std::string> metadataSearch(const std::string& id,
                                                            const std::string& query_json);
    std::expected<std::string, std::string> importSubmit(const std::string& id,
                                                         const std::string& params_json,
                                                         const std::string& staging_dir);
    std::expected<std::string, std::string> recommend(const std::string& id,
                                                      const std::string& query_json);
    bool scrobble(const std::string& id, const std::string& event_json, std::string& error);

    // Рассылает событие всем включённым bridge-аддонам (best-effort, ошибки в консоль).
    void notifyAll(const std::string& event_json);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace Mb
