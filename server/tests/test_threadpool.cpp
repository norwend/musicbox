// mb-threadpool-tests: ASYNC-3 — ограниченный пул потоков.
//
// 1. submit/выполнение из N потоков: все задачи выполнены, порядок не гарантируется.
// 2. overflow при max_pending=2: политика вызвана, уже стоящие в очереди задачи
//    не теряются (выполняются), переполнившая — нет.
import std;
import mb.http;

int main() {
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::cerr << "FAIL: " << what << '\n';
            ++failures;
        }
    };

    // ---- 1. submit/выполнение из N потоков ----
    {
        constexpr int kJobs = 200;
        std::mutex order_mutex;
        std::vector<int> order;
        std::atomic<int> done{0};
        {
            Mb::httpd::ThreadPool pool(4, 256);
            for (int i = 0; i < kJobs; ++i) {
                pool.submit([&, i] {
                    {
                        std::lock_guard lock(order_mutex);
                        order.push_back(i);
                    }
                    done.fetch_add(1);
                });
            }
            for (int i = 0; i < 500 && done.load() < kJobs; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        check(done.load() == kJobs, "all submitted jobs executed");
        check(order.size() == static_cast<std::size_t>(kJobs), "each job recorded once");
        std::ranges::sort(order);
        bool all_present = true;
        for (int i = 0; i < kJobs; ++i) {
            if (order[static_cast<std::size_t>(i)] != i) all_present = false;
        }
        check(all_present, "jobs executed exactly once (order not guaranteed)");
    }

    // ---- 2. overflow: max_pending=2 ----
    {
        std::mutex mutex;
        std::condition_variable release_cv;
        bool release = false;
        std::atomic<bool> first_started{false};
        std::atomic<int> executed{0};

        Mb::httpd::ThreadPool pool(1, 2);
        check(pool.pending() == 0, "fresh pool has empty queue");
        pool.submit([&] {
            first_started.store(true);
            std::unique_lock lock(mutex);
            release_cv.wait(lock, [&] { return release; });
            executed.fetch_add(1);
        });
        for (int i = 0; i < 500 && !first_started.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(first_started.load(), "worker picked the first job");

        std::atomic<int> overflow_calls{0};
        const auto policy = [&](std::size_t pending) {
            check(pending == 2, "overflow policy sees full queue size");
            overflow_calls.fetch_add(1);
        };
        pool.submit([&] { executed.fetch_add(1); }, policy);  // в очередь (1)
        pool.submit([&] { executed.fetch_add(1); }, policy);  // в очередь (2)
        pool.submit([&] { executed.fetch_add(1); }, policy);  // переполнение

        check(overflow_calls.load() == 1, "overflow policy called exactly once");
        check(pool.pending() == 2, "overflowing job was not queued");

        {
            std::lock_guard lock(mutex);
            release = true;
        }
        release_cv.notify_all();
        for (int i = 0; i < 500 && executed.load() < 3; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        check(executed.load() == 3, "queued jobs executed, overflow job rejected");
        check(pool.pending() == 0, "queue drained");
    }

    if (failures == 0) {
        std::cout << "mb-threadpool-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mb-threadpool-tests: " << failures << " check(s) failed\n";
    return 1;
}
