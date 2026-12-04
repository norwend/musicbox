#include "mbcore/queue.hpp"

#include <algorithm>

namespace mbcore {

void Queue::clear() {
    tracks_.clear();
    order_.clear();
    current_.reset();
}

void Queue::set_tracks(std::vector<Track> tracks) {
    tracks_ = std::move(tracks);
    current_.reset();
    rebuild_order();
}

void Queue::append(Track track) {
    tracks_.push_back(std::move(track));
    rebuild_order();
}

void Queue::insert(std::size_t index, Track track) {
    index = std::min(index, tracks_.size());
    tracks_.insert(tracks_.begin() + static_cast<std::ptrdiff_t>(index), std::move(track));
    if (current_ && index <= *current_) ++*current_;
    rebuild_order();
}

void Queue::remove(std::size_t index) {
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
    rebuild_order();
}

const Track* Queue::current() const {
    if (!current_ || *current_ >= tracks_.size()) return nullptr;
    return &tracks_[*current_];
}

void Queue::set_shuffle(bool on, unsigned seed) {
    shuffle_ = on;
    rng_.seed(seed);
    rebuild_order();
}

void Queue::set_repeat(RepeatMode mode) { repeat_ = mode; }

void Queue::rebuild_order() {
    order_.resize(tracks_.size());
    for (std::size_t i = 0; i < tracks_.size(); ++i) order_[i] = i;
    if (shuffle_) std::shuffle(order_.begin(), order_.end(), rng_);
}

std::optional<std::size_t> Queue::next_index() {
    if (tracks_.empty()) return std::nullopt;
    if (order_.empty()) rebuild_order();
    if (!current_) return order_.front();
    const auto it = std::find(order_.begin(), order_.end(), *current_);
    if (it == order_.end()) return order_.front();
    const auto pos = static_cast<std::size_t>(std::distance(order_.begin(), it));
    if (pos + 1 < order_.size()) return order_[pos + 1];
    if (repeat_ == RepeatMode::all) return order_.front();
    return std::nullopt;
}

std::optional<std::size_t> Queue::previous_index() {
    if (tracks_.empty()) return std::nullopt;
    if (order_.empty()) rebuild_order();
    if (!current_) return order_.back();
    const auto it = std::find(order_.begin(), order_.end(), *current_);
    if (it == order_.end()) return order_.back();
    const auto pos = static_cast<std::size_t>(std::distance(order_.begin(), it));
    if (pos > 0) return order_[pos - 1];
    if (repeat_ == RepeatMode::all) return order_.back();
    return std::nullopt;
}

std::optional<Track> Queue::next() {
    const auto index = next_index();
    if (!index) return std::nullopt;
    current_ = *index;
    return tracks_[*index];
}

std::optional<Track> Queue::previous() {
    const auto index = previous_index();
    if (!index) return std::nullopt;
    current_ = *index;
    return tracks_[*index];
}

bool Queue::select(std::size_t index) {
    if (index >= tracks_.size()) return false;
    current_ = index;
    return true;
}

std::optional<Track> Queue::advance_after_finish() {
    if (repeat_ == RepeatMode::one && current_) return tracks_[*current_];
    return next();
}

}  // namespace mbcore
