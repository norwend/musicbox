/* mb.plugins.cppm — реестр аддонов: загрузка .so, enable/disable, события и
 * точки расширения (docs/specs/plugins-v4.md, ABI v4).
 *
 * ABI аддонов — модуль mb.plugin (server/plugins/sdk/mb.plugin.cppm).
 * Реализация — mb.plugins_impl.cpp (dlopen/dlsym в implementation unit).
 */
export module mb.plugins;

export import std;
import mb.db;

export namespace Mb {

struct PluginContributes {
    bool feed = false;
    bool trackMenu = false;
    bool profileMenu = false;
    bool serverMenu = false;
};

struct PluginInfo {
    std::string id;
    std::string name;
    std::string version;
    /* Информационный массив для /providers (PLUG-8): производный от
       contributes+events; не является типами плагинов и не фильтруется ядром. */
    std::vector<std::string> capabilities;
    /* Подписки на события шины из манифеста (PLUG-2/PLUG-3). */
    std::vector<std::string> events;
    /* Точки расширения из манифеста (PLUG-4…PLUG-6). */
    PluginContributes contributes;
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
    // capability — фильтр по информационному массиву PluginInfo::capabilities.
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
    /* PLUG-4…PLUG-6: вызовы точек расширения у конкретного аддона. */
    std::expected<std::string, std::string> feed(const std::string& id,
                                                 const std::string& query_json);
    std::expected<std::string, std::string> trackMenu(const std::string& id,
                                                      const std::string& track_json);
    std::expected<std::string, std::string> profileMenu(const std::string& id);
    std::expected<std::string, std::string> serverMenu(const std::string& id);
    std::expected<std::string, std::string> action(const std::string& id,
                                                   const std::string& action_id,
                                                   const std::string& payload_json);
    /* PLUG-3: имена включённых аддонов, подписанных на событие type. */
    std::vector<std::string> eventSubscribers(const std::string& type) const;
    /* Конвейеры метаданных: включённые аддоны с соответствующим ABI-колбэком.
       capabilities метаданных удалены из манифеста — выбор по наличию колбэка. */
    std::vector<std::string> enabledWithMetadataSearch() const;
    std::vector<std::string> enabledWithMetadataFetch() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace Mb
