/* mb.events.cppm — шина событий сервера (mb.events).
 *
 * Потокобезопасный синглтон: издатели шлют готовые JSON-сообщения вида
 * {"type":"...","data":<json>}, подписчики получают их строкой. Колбэки
 * вызываются ПОД мьютексом шины и обязаны быть быстрыми — только положить
 * сообщение в свою очередь, без блокировок и вложенных вызовов шины.
 */
export module mb.events;

export import std;

export namespace Mb {

class EventBus {
public:
    // Единственный экземпляр процесса (thread-safe magic static).
    static EventBus& instance() {
        static EventBus bus;
        return bus;
    }

    EventBus(const EventBus&) = delete;
    EventBus& operator=(const EventBus&) = delete;

    // Подписка; возвращает id для unsubscribe. Колбэк вызывается под мьютексом шины.
    std::uint64_t subscribe(std::function<void(std::string_view)> callback) {
        std::lock_guard lock(mu_);
        const auto id = ++next_id_;
        subscribers_.emplace(id, std::move(callback));
        return id;
    }

    void unsubscribe(std::uint64_t id) {
        std::lock_guard lock(mu_);
        subscribers_.erase(id);
    }

    // data_json — уже готовый JSON-объект или null; сообщение =
    // {"type":"<type>","data":<data_json>}.
    void publish(std::string type, std::string data_json) {
        std::string message;
        message.reserve(type.size() + data_json.size() + 20);
        message += "{\"type\":\"";
        message += type;
        message += "\",\"data\":";
        message += data_json;
        message.push_back('}');
        std::lock_guard lock(mu_);
        for (const auto& [_, callback] : subscribers_) callback(message);
    }

private:
    EventBus() = default;

    std::mutex mu_;
    std::unordered_map<std::uint64_t, std::function<void(std::string_view)>> subscribers_;
    std::uint64_t next_id_ = 0;
};

}  // namespace Mb
