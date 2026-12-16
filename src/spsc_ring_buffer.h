#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <vector>

namespace genjam {

// Lock-free Single-Producer Single-Consumer (SPSC) ring buffer for interleaved
// stereo float32 audio frames (2 floats per frame: L, R).
class SpscRingBuffer {
public:
    static constexpr size_t kChannels = 2;

    explicit SpscRingBuffer(size_t min_capacity_frames = 32768) {
        init(min_capacity_frames);
    }

    SpscRingBuffer(const SpscRingBuffer &) = delete;
    SpscRingBuffer & operator=(const SpscRingBuffer &) = delete;

    void init(size_t min_capacity_frames) {
        capacity_ = next_power_of_two(std::max<size_t>(min_capacity_frames, 2));
        mask_ = capacity_ - 1;
        storage_.assign(capacity_ * kChannels, 0.0f);
        write_idx_.store(0, std::memory_order_relaxed);
        read_idx_.store(0, std::memory_order_relaxed);
    }

    // Resets both cursors to zero. ONLY call when both producer and consumer
    // threads are stopped or quiesced; while running, use consumer discard().
    void clear() noexcept {
        write_idx_.store(0, std::memory_order_relaxed);
        read_idx_.store(0, std::memory_order_relaxed);
    }

    [[nodiscard]] size_t capacity() const noexcept {
        return capacity_;
    }

    [[nodiscard]] size_t available_read() const noexcept {
        const size_t w = write_idx_.load(std::memory_order_acquire);
        const size_t r = read_idx_.load(std::memory_order_acquire);
        return w - r;
    }

    [[nodiscard]] size_t available_write() const noexcept {
        const size_t w = write_idx_.load(std::memory_order_acquire);
        const size_t r = read_idx_.load(std::memory_order_acquire);
        return capacity_ - (w - r);
    }

    size_t push(const float * stereo_interleaved, size_t frames) noexcept {
        if (frames == 0 || stereo_interleaved == nullptr) {
            return 0;
        }
        const size_t w = write_idx_.load(std::memory_order_relaxed);
        const size_t r = read_idx_.load(std::memory_order_acquire);
        const size_t free_frames = capacity_ - (w - r);
        const size_t to_write = std::min(frames, free_frames);
        if (to_write == 0) {
            return 0;
        }

        const size_t pos = w & mask_;
        const size_t first = std::min(to_write, capacity_ - pos);
        std::memcpy(storage_.data() + pos * kChannels,
                    stereo_interleaved,
                    first * kChannels * sizeof(float));

        const size_t second = to_write - first;
        if (second > 0) {
            std::memcpy(storage_.data(),
                        stereo_interleaved + first * kChannels,
                        second * kChannels * sizeof(float));
        }

        write_idx_.store(w + to_write, std::memory_order_release);
        return to_write;
    }

    size_t pop(float * stereo_interleaved, size_t frames) noexcept {
        if (frames == 0 || stereo_interleaved == nullptr) {
            return 0;
        }
        const size_t r = read_idx_.load(std::memory_order_relaxed);
        const size_t w = write_idx_.load(std::memory_order_acquire);
        const size_t avail = w - r;
        const size_t to_read = std::min(frames, avail);
        if (to_read == 0) {
            return 0;
        }

        const size_t pos = r & mask_;
        const size_t first = std::min(to_read, capacity_ - pos);
        std::memcpy(stereo_interleaved,
                    storage_.data() + pos * kChannels,
                    first * kChannels * sizeof(float));

        const size_t second = to_read - first;
        if (second > 0) {
            std::memcpy(stereo_interleaved + first * kChannels,
                        storage_.data(),
                        second * kChannels * sizeof(float));
        }

        read_idx_.store(r + to_read, std::memory_order_release);
        return to_read;
    }

    size_t discard(size_t frames) noexcept {
        if (frames == 0) {
            return 0;
        }
        const size_t r = read_idx_.load(std::memory_order_relaxed);
        const size_t w = write_idx_.load(std::memory_order_acquire);
        const size_t to_drop = std::min(frames, w - r);
        if (to_drop > 0) {
            read_idx_.store(r + to_drop, std::memory_order_release);
        }
        return to_drop;
    }

private:
    static size_t next_power_of_two(size_t n) noexcept {
        if (n <= 2) {
            return 2;
        }
        --n;
        n |= n >> 1;
        n |= n >> 2;
        n |= n >> 4;
        n |= n >> 8;
        n |= n >> 16;
        if constexpr (sizeof(size_t) >= 8) {
            n |= n >> 32;
        }
        return n + 1;
    }

    size_t capacity_ = 0;
    size_t mask_ = 0;
    std::vector<float> storage_;

    alignas(64) std::atomic<size_t> write_idx_{0};
    alignas(64) std::atomic<size_t> read_idx_{0};
};

}  // namespace genjam
