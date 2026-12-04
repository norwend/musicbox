/* mb.jobs.cppm — очередь фоновых задач сервера (импорт, обогащение).
 *
 * Фаза 2, в памяти: задачи живут до перезапуска сервера. Персистентность и
 * прогресс по WS — следующие инкременты.
 */
export module mb.jobs;

export import std;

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
    std::string create(const std::string& kind) {
        std::lock_guard lock(mu_);
        const auto id = "job-" + std::to_string(++next_);
        Job job;
        job.id = id;
        job.kind = kind;
        jobs_.emplace(id, std::move(job));
        return id;
    }

    void markRunning(const std::string& id, int progress = 10) {
        update(id, [&](Job& job) {
            job.status = "running";
            job.progress = progress;
        });
    }

    void appendLog(const std::string& id, std::string line) {
        update(id, [&](Job& job) { job.log.push_back(std::move(line)); });
    }

    void finish(const std::string& id, std::string result_json) {
        update(id, [&](Job& job) {
            job.status = "done";
            job.progress = 100;
            job.result_json = std::move(result_json);
        });
    }

    void fail(const std::string& id, std::string error) {
        update(id, [&](Job& job) {
            job.status = "failed";
            job.error = std::move(error);
        });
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
    void update(const std::string& id, F&& apply) {
        std::lock_guard lock(mu_);
        const auto it = jobs_.find(id);
        if (it != jobs_.end()) apply(it->second);
    }

    mutable std::mutex mu_;
    std::unordered_map<std::string, Job> jobs_;
    std::uint64_t next_ = 0;
};

}  // namespace Mb
