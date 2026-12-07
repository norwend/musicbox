#include "mbcore/queue.hpp"

#include <algorithm>

namespace MBCore {

void Queue::clear() {
    std::scoped_lock lock(mutex_);
    tracks_.clear();
    order_.clear();
    current_.reset();
}

void Queue::setTracks(std::vector<Track> tracks) {
    std::scoped_lock lock(mutex_);
    tracks_ = std::move(tracks);
    current_.reset();
    rebuildOrder();
}

void Queue::append(Track track) {
    std::scoped_lock lock(mutex_);
    tracks_.push_back(std::move(track));
    rebuildOrder();
}

void Queue::insert(std::size_t index, Track track) {
    std::scoped_lock lock(mutex_);
    index = std::min(index, tracks_.size());
    tracks_.insert(tracks_.begin() + static_cast<std::ptrdiff_t>(index), std::move(track));
    if (current_ && index <= *current_) ++*current_;
    rebuildOrder();
}

void Queue::remove(std::size_t index) {
    std::scoped_lock lock(mutex_);
    if (index >= tracks_.size()) return;
    tracks_.erase(tracks_.begin() + static_cast<std::ptrdiff_t>(index));
    if (tracks_.empty()) {
        current_.reset();
    } else if (current_) {
        if (index < *current_) {
            --*current_;
        } else if (index == *current_) {
            *current_ = std::min(*current_, tracks_.size() - 1);
        }
    }
    rebuildOrder();
}

std::optional<Track> Queue::current() const {
    std::scoped_lock lock(mutex_);
    if (!current_ || *current_ >= tracks_.size()) return std::nullopt;
    return tracks_[*current_];
}

std::vector<Track> Queue::upcoming() const {
    std::scoped_lock lock(mutex_);
    std::vector<Track> result;
    if (tracks_.empty()) return result;
    std::size_t start = 0;
    if (current_) {
        const auto it = std::find(order_.begin(), order_.end(), *current_);
        if (it != order_.end()) {
            start = static_cast<std::size_t>(std::distance(order_.begin(), it)) + 1;
        }
    }
    if (start < order_.size()) result.reserve(order_.size() - start);
    for (std::size_t i = start; i < order_.size(); ++i) result.push_back(tracks_[order_[i]]);
    return result;
}

void Queue::setShuffle(bool on, unsigned seed) {
    std::scoped_lock lock(mutex_);
    shuffle_ = on;
    rng_.seed(seed);
    rebuildOrder();
}

void Queue::setRepeat(RepeatMode mode) {
    std::scoped_lock lock(mutex_);
    repeat_ = mode;
}

void Queue::rebuildOrder() {
    order_.resize(tracks_.size());
    for (std::size_t i = 0; i < tracks_.size(); ++i) order_[i] = i;
    if (shuffle_) std::shuffle(order_.begin(), order_.end(), rng_);
}

std::optional<std::size_t> Queue::nextIndex() {
    if (tracks_.empty()) return std::nullopt;
    if (order_.empty()) rebuildOrder();
    if (!current_) return order_.front();
    const auto it = std::find(order_.begin(), order_.end(), *current_);
    if (it == order_.end()) return order_.front();
    const auto pos = static_cast<std::size_t>(std::distance(order_.begin(), it));
    if (pos + 1 < order_.size()) return order_[pos + 1];
    if (repeat_ == RepeatMode::all) return order_.front();
    return std::nullopt;
}

std::optional<std::size_t> Queue::previousIndex() {
    if (tracks_.empty()) return std::nullopt;
    if (order_.empty()) rebuildOrder();
    if (!current_) return order_.back();
    const auto it = std::find(order_.begin(), order_.end(), *current_);
    if (it == order_.end()) return order_.back();
    const auto pos = static_cast<std::size_t>(std::distance(order_.begin(), it));
    if (pos > 0) return order_[pos - 1];
    if (repeat_ == RepeatMode::all) return order_.back();
    return std::nullopt;
}

std::optional<Track> Queue::next() {
    std::scoped_lock lock(mutex_);
    const auto index = nextIndex();
    if (!index) return std::nullopt;
    current_ = *index;
    return tracks_[*index];
}

std::optional<Track> Queue::previous() {
    std::scoped_lock lock(mutex_);
    const auto index = previousIndex();
    if (!index) return std::nullopt;
    current_ = *index;
    return tracks_[*index];
}

bool Queue::select(std::size_t index) {
    std::scoped_lock lock(mutex_);
    if (index >= tracks_.size()) return false;
    current_ = index;
    return true;
}

std::optional<Track> Queue::advanceAfterFinish() {
    std::scoped_lock lock(mutex_);
    // next() здесь вызывать нельзя: он берёт тот же std::mutex (рекурсивный lock
    // был бы UB), поэтому повторяем его тело через приватный nextIndex().
    if (repeat_ == RepeatMode::one && current_ && *current_ < tracks_.size()) {
        return tracks_[*current_];
    }
    const auto index = nextIndex();
    if (!index) return std::nullopt;
    current_ = *index;
    return tracks_[*index];
}

}  // namespace mbcore
