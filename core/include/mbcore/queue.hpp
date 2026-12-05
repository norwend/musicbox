#pragma once
// mbcore: очередь воспроизведения (состояние, shuffle, repeat).

#include "models.hpp"

#include <cstddef>
#include <optional>
#include <random>
#include <vector>

namespace MBCore {

enum class RepeatMode { off, all, one };

class Queue {
public:
    void clear();
    void setTracks(std::vector<Track> tracks);
    void append(Track track);
    void insert(std::size_t index, Track track);
    void remove(std::size_t index);

    [[nodiscard]] const std::vector<Track>& tracks() const { return tracks_; }
    [[nodiscard]] std::optional<std::size_t> currentIndex() const { return current_; }
    [[nodiscard]] const Track* current() const;

    // Треки после current в порядке order_ (без current — все в порядке order_).
    // Состояние не меняет.
    [[nodiscard]] std::vector<Track> upcoming() const;

    void setShuffle(bool on, unsigned seed = std::random_device{}());
    void setRepeat(RepeatMode mode);
    [[nodiscard]] bool shuffle() const { return shuffle_; }
    [[nodiscard]] RepeatMode repeat() const { return repeat_; }

    // Возвращают следующий/предыдущий трек и делают его текущим.
    std::optional<Track> next();
    std::optional<Track> previous();
    bool select(std::size_t index);

    // Текущий трек закончился: учитывает RepeatMode::one (повтор) / all (новый круг).
    std::optional<Track> advanceAfterFinish();

private:
    void rebuildOrder();
    std::optional<std::size_t> nextIndex();
    std::optional<std::size_t> previousIndex();

    std::vector<Track> tracks_;
    std::vector<std::size_t> order_;  // порядок воспроизведения (индексы в tracks_)
    std::optional<std::size_t> current_;
    bool shuffle_ = false;
    RepeatMode repeat_ = RepeatMode::off;
    std::mt19937 rng_;
};

}  // namespace mbcore
