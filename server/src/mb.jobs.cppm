/* mb.jobs.cppm — очередь фоновых задач сервера (импорт, обогащение).
 *
 * Задачи персистентны: write-through в SQLite (таблица jobs). При рестарте
 * незавершённые (queued/running) помечаются failed «interrupted by restart».
 */
export module mb.jobs;

export import std;
import mb.db;
import mb.events;

export namespace Mb {

struct Job {
    std::string id;
    std::string kind;
    std::string status = "queued";  // queued | running | done | failed
    int progress = 0;
    std::vector<std::string> log;
    std::string result_json;
    std::string error;
};

class JobStore {
public:
    explicit JobStore(Db& database) : db_(database) {
        for (const auto& row : db_.loadJobs()) {
            Job job;
            job.id = row.id;
            job.kind = row.kind;
            job.status = row.status;
            job.progress = row.progress;
            job.result_json = row.result_json;
            job.error = row.error;
            std::size_t start = 0;
            while (start < row.log.size()) {
                const auto end = row.log.find('\n', start);
                const auto len = end == std::string::npos ? std::string::npos : end - start;
                job.log.push_back(row.log.substr(start, len));
                if (end == std::string::npos) break;
                start = end + 1;
            }
            if (job.status == "queued" || job.status == "running") {
                job.status = "failed";
                job.error = "interrupted by restart";
            }
            if (const auto dash = job.id.rfind('-'); dash != std::string::npos) {
                try {
                    next_ = std::max(next_, static_cast<std::uint64_t>(std::stoull(job.id.substr(dash + 1))));
                } catch (const std::exception&) {
                    // нестандартный id — пропускаем
                }
            }
            const auto id = job.id;
            jobs_.emplace(id, std::move(job));
        }
        for (const auto& [id, job] : jobs_) {
            persist(id, job);
            // Рестарт-пометка interrupted публикуется в шину, как обычный fail.
            if (job.status == "failed" && job.error == "interrupted by restart") {
                publishJob(job);
            }
        }
    }

    std::string create(const std::string& kind) {
        std::lock_guard lock(mu_);
        const auto id = "job-" + std::to_string(++next_);
        Job job;
        job.id = id;
        job.kind = kind;
        jobs_.emplace(id, job);
        persist(id, job);
        publishJob(job);
        return id;
    }

    void markRunning(const std::string& id, int progress = 10) {
        const auto updated = update(id, [&](Job& job) {
            job.status = "running";
            job.progress = progress;
        });
        if (updated) publishJob(*updated);
    }

    void appendLog(const std::string& id, std::string line) {
        (void)update(id, [&](Job& job) { job.log.push_back(std::move(line)); });
    }

    // Прогресс длинной задачи (0..100). Публикует job-событие, чтобы клиент
    // по WebSocket видел движение без опроса GET /jobs/{id}.
    void updateProgress(const std::string& id, int progress) {
        const int clamped = std::clamp(progress, 0, 100);
        const auto updated = update(id, [&](Job& job) { job.progress = clamped; });
        if (updated) publishJob(*updated);
    }

    void finish(const std::string& id, std::string result_json) {
        const auto updated = update(id, [&](Job& job) {
            job.status = "done";
            job.progress = 100;
            job.result_json = std::move(result_json);
        });
        if (updated) publishJob(*updated);
    }

    void fail(const std::string& id, std::string error) {
        const auto updated = update(id, [&](Job& job) {
            job.status = "failed";
            job.error = std::move(error);
        });
        if (updated) publishJob(*updated);
    }

    [[nodiscard]] std::optional<Job> get(const std::string& id) const {
        std::lock_guard lock(mu_);
        const auto it = jobs_.find(id);
        if (it == jobs_.end()) return std::nullopt;
        return it->second;
    }

    [[nodiscard]] std::vector<Job> list() const {
        std::lock_guard lock(mu_);
        std::vector<Job> out;
        out.reserve(jobs_.size());
        for (const auto& [_, job] : jobs_) out.push_back(job);
        return out;
    }

private:
    template <class F>
    std::optional<Job> update(const std::string& id, F&& apply) {
        std::lock_guard lock(mu_);
        const auto it = jobs_.find(id);
        if (it == jobs_.end()) return std::nullopt;
        apply(it->second);
        persist(id, it->second);
        return it->second;
    }

    // Экранирование кавычек для JSON-строки (достаточно для error/id/kind).
    static std::string escapeJson(std::string_view value) {
        std::string out;
        out.reserve(value.size());
        for (const char c : value) {
            if (c == '"') out += "\\\"";
            else out.push_back(c);
        }
        return out;
    }

    // Ручной JSON-событие задачи: {"id","kind","status","progress","error"?}.
    static std::string jobEvent(const Job& job) {
        std::string json = "{\"id\":\"";
        json += escapeJson(job.id);
        json += "\",\"kind\":\"";
        json += escapeJson(job.kind);
        json += "\",\"status\":\"";
        json += escapeJson(job.status);
        json += "\",\"progress\":";
        json += std::to_string(job.progress);
        if (!job.error.empty()) {
            json += ",\"error\":\"";
            json += escapeJson(job.error);
            json.push_back('"');
        }
        json.push_back('}');
        return json;
    }

    // PLUG-2: существующее событие job сохраняется; job.updated — то же
    // изменение задачи в конверте {"job":{...}} для подписчиков манифеста.
    static void publishJob(const Job& job) {
        const std::string payload = jobEvent(job);
        EventBus::instance().publish("job", payload);
        EventBus::instance().publish("job.updated", "{\"job\":" + payload + "}");
    }

    void persist(const std::string& id, const Job& job) {
        std::string log;
        for (const auto& line : job.log) {
            log += line;
            log.push_back('\n');
        }
        db_.saveJob(id, job.kind, job.status, job.progress, log, job.result_json, job.error);
    }

    Db& db_;
    mutable std::mutex mu_;
    std::unordered_map<std::string, Job> jobs_;
    std::uint64_t next_ = 0;
};

}  // namespace Mb
