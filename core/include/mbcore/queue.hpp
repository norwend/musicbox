#pragma once
// mbcore: очередь воспроизведения (состояние, shuffle, repeat).

#include "models.hpp"

#include <cstddef>
#include <optional>
#include <random>
#include <vector>

namespace mbcore {

enum class RepeatMode { off, all, one };

class Queue {
public:
    void clear();
    void set_tracks(std::vector<Track> tracks);
    void append(Track track);
    void insert(std::size_t index, Track track);
    void remove(std::size_t index);

    [[nodiscard]] const std::vector<Track>& tracks() const { return tracks_; }
    [[nodiscard]] std::optional<std::size_t> current_index() const { return current_; }
    [[nodiscard]] const Track* current() const;

    void set_shuffle(bool on, unsigned seed = std::random_device{}());
    void set_repeat(RepeatMode mode);
    [[nodiscard]] bool shuffle() const { return shuffle_; }
    [[nodiscard]] RepeatMode repeat() const { return repeat_; }

    // Возвращают следующий/предыдущий трек и делают его текущим.
    std::optional<Track> next();
    std::optional<Track> previous();
    bool select(std::size_t index);

    // Текущий трек закончился: учитывает RepeatMode::one (повтор) / all (новый круг).
    std::optional<Track> advance_after_finish();

private:
    void rebuild_order();
    std::optional<std::size_t> next_index();
    std::optional<std::size_t> previous_index();

    std::vector<Track> tracks_;
    std::vector<std::size_t> order_;  // порядок воспроизведения (индексы в tracks_)
    std::optional<std::size_t> current_;
    bool shuffle_ = false;
    RepeatMode repeat_ = RepeatMode::off;
    std::mt19937 rng_;
};

}  // namespace mbcore
