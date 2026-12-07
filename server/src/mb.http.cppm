/* mb.http.cppm — интерфейс HTTP-модуля (REST API и Range-стриминг).
 *
 * Публичный контракт — Mb::runHttpServer; реализации групп маршрутов и
 * общие помощники живут в партиции mb.http:shared и implementation units, чтобы
 * boost-типы не пересекали границу модуля.
 */
export module mb.http;

export import std;
import mb.core;
import mb.db;
import mb.plugins;
import mb.jobs;

export namespace Mb {
void runHttpServer(const Config& cfg, Db& database, PluginHost& plugins, JobStore& jobs);
}

// ASYNC-3: ограниченный пул потоков вместо потока на соединение. Задачи
// принимаются, пока очередь короче max_pending; при переполнении задача НЕ
// ставится в очередь, а вызывается on_overflow(pending) (сервер отвечает 503).
export namespace Mb::httpd {

// ASYNC-4: тело запроса читается целиком (http::string_body) с лимитом 512 МБ —
// осознанный компромисс: upload — операция владельца, не массовая. Стриминг
// multipart на диск отложен в backlog (ADR-0014, ASYNC-FUTURE-UPLOAD).
inline constexpr std::uint64_t kMaxRequestBodyBytes = 512ULL * 1024 * 1024;

class ThreadPool {
public:
    using Task = std::function<void()>;
    using OverflowHandler = std::function<void(std::size_t pending)>;

    // threads — число воркеров (0 трактуется как 1); max_pending — предел очереди:
    // submit при queue_.size() >= max_pending не ставит задачу, а вызывает политику.
    ThreadPool(std::size_t threads, std::size_t max_pending);
    ~ThreadPool();
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    // Пустая on_overflow — задача при переполнении отбрасывается (без исключения).
    void submit(Task task, OverflowHandler on_overflow = {});

    [[nodiscard]] std::size_t pending() const;

private:
    void workerLoop();

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Task> queue_;
    std::size_t max_pending_;
    bool stopping_ = false;
    std::vector<std::thread> workers_;
};

}  // namespace Mb::httpd
