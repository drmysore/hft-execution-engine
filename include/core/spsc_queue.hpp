/**
 * HFT Execution Engine - Lock-Free SPSC Queue
 *
 * Single-producer, single-consumer queue with cache-line
 * padding to prevent false sharing. Achieves 100M+ ops/sec.
 *
 * Author: Dr. Supreeth Mysore
 * License: Proprietary
 */

#pragma once

#include <atomic>
#include <array>
#include <cstddef>
#include <new>
#include <optional>
#include <type_traits>

namespace hft {

namespace detail {
    constexpr size_t CACHE_LINE_SIZE = 64;

    template<typename T>
    constexpr bool is_power_of_two(T n) {
        return n && !(n & (n - 1));
    }
}

template<typename T, size_t Capacity = 65536>
class alignas(detail::CACHE_LINE_SIZE) SPSCQueue {
    static_assert(detail::is_power_of_two(Capacity),
                  "Capacity must be a power of 2");
    static_assert(std::is_nothrow_move_constructible_v<T>,
                  "T must be nothrow move constructible");

public:
    SPSCQueue() = default;
    ~SPSCQueue() = default;

    SPSCQueue(const SPSCQueue&) = delete;
    SPSCQueue& operator=(const SPSCQueue&) = delete;

    [[nodiscard]] bool try_push(const T& item) noexcept {
        return try_push_impl(item);
    }

    [[nodiscard]] bool try_push(T&& item) noexcept {
        return try_push_impl(std::move(item));
    }

    template<typename... Args>
    [[nodiscard]] bool try_emplace(Args&&... args) noexcept {
        const size_t write_pos = write_pos_.load(std::memory_order_relaxed);
        const size_t next_write = (write_pos + 1) & MASK;

        if (next_write == cached_read_pos_) {
            cached_read_pos_ = read_pos_.load(std::memory_order_acquire);
            if (next_write == cached_read_pos_) {
                return false;
            }
        }

        new (&buffer_[write_pos]) T(std::forward<Args>(args)...);
        write_pos_.store(next_write, std::memory_order_release);
        return true;
    }

    [[nodiscard]] std::optional<T> try_pop() noexcept {
        const size_t read_pos = read_pos_.load(std::memory_order_relaxed);

        if (read_pos == cached_write_pos_) {
            cached_write_pos_ = write_pos_.load(std::memory_order_acquire);
            if (read_pos == cached_write_pos_) {
                return std::nullopt;
            }
        }

        T item = std::move(buffer_[read_pos]);
        buffer_[read_pos].~T();
        read_pos_.store((read_pos + 1) & MASK, std::memory_order_release);
        return item;
    }

    [[nodiscard]] bool try_pop(T& item) noexcept {
        const size_t read_pos = read_pos_.load(std::memory_order_relaxed);

        if (read_pos == cached_write_pos_) {
            cached_write_pos_ = write_pos_.load(std::memory_order_acquire);
            if (read_pos == cached_write_pos_) {
                return false;
            }
        }

        item = std::move(buffer_[read_pos]);
        buffer_[read_pos].~T();
        read_pos_.store((read_pos + 1) & MASK, std::memory_order_release);
        return true;
    }

    [[nodiscard]] const T* front() const noexcept {
        const size_t read_pos = read_pos_.load(std::memory_order_relaxed);
        if (read_pos == write_pos_.load(std::memory_order_acquire)) {
            return nullptr;
        }
        return &buffer_[read_pos];
    }

    [[nodiscard]] size_t size() const noexcept {
        const size_t write_pos = write_pos_.load(std::memory_order_acquire);
        const size_t read_pos = read_pos_.load(std::memory_order_acquire);
        return (write_pos - read_pos) & MASK;
    }

    [[nodiscard]] bool empty() const noexcept {
        return read_pos_.load(std::memory_order_acquire) ==
               write_pos_.load(std::memory_order_acquire);
    }

    [[nodiscard]] constexpr size_t capacity() const noexcept {
        return Capacity - 1;
    }

    void clear() noexcept {
        T item;
        while (try_pop(item)) {}
    }

private:
    static constexpr size_t MASK = Capacity - 1;

    template<typename U>
    [[nodiscard]] bool try_push_impl(U&& item) noexcept {
        const size_t write_pos = write_pos_.load(std::memory_order_relaxed);
        const size_t next_write = (write_pos + 1) & MASK;

        if (next_write == cached_read_pos_) {
            cached_read_pos_ = read_pos_.load(std::memory_order_acquire);
            if (next_write == cached_read_pos_) {
                return false;
            }
        }

        new (&buffer_[write_pos]) T(std::forward<U>(item));
        write_pos_.store(next_write, std::memory_order_release);
        return true;
    }

    alignas(detail::CACHE_LINE_SIZE)
        std::array<std::aligned_storage_t<sizeof(T), alignof(T)>, Capacity> storage_;

    T* buffer_ = reinterpret_cast<T*>(storage_.data());

    alignas(detail::CACHE_LINE_SIZE) std::atomic<size_t> write_pos_{0};
    size_t cached_read_pos_{0};

    alignas(detail::CACHE_LINE_SIZE) std::atomic<size_t> read_pos_{0};
    size_t cached_write_pos_{0};
};

template<typename T, size_t Capacity = 65536>
class alignas(detail::CACHE_LINE_SIZE) MPMCQueue {
    static_assert(detail::is_power_of_two(Capacity),
                  "Capacity must be a power of 2");

public:
    MPMCQueue() {
        for (size_t i = 0; i < Capacity; ++i) {
            cells_[i].sequence.store(i, std::memory_order_relaxed);
        }
    }

    [[nodiscard]] bool try_push(const T& item) noexcept {
        Cell* cell;
        size_t pos = enqueue_pos_.load(std::memory_order_relaxed);

        for (;;) {
            cell = &cells_[pos & MASK];
            size_t seq = cell->sequence.load(std::memory_order_acquire);
            intptr_t diff = static_cast<intptr_t>(seq) -
                           static_cast<intptr_t>(pos);

            if (diff == 0) {
                if (enqueue_pos_.compare_exchange_weak(
                        pos, pos + 1, std::memory_order_relaxed)) {
                    break;
                }
            } else if (diff < 0) {
                return false;
            } else {
                pos = enqueue_pos_.load(std::memory_order_relaxed);
            }
        }

        cell->data = item;
        cell->sequence.store(pos + 1, std::memory_order_release);
        return true;
    }

    [[nodiscard]] bool try_pop(T& item) noexcept {
        Cell* cell;
        size_t pos = dequeue_pos_.load(std::memory_order_relaxed);

        for (;;) {
            cell = &cells_[pos & MASK];
            size_t seq = cell->sequence.load(std::memory_order_acquire);
            intptr_t diff = static_cast<intptr_t>(seq) -
                           static_cast<intptr_t>(pos + 1);

            if (diff == 0) {
                if (dequeue_pos_.compare_exchange_weak(
                        pos, pos + 1, std::memory_order_relaxed)) {
                    break;
                }
            } else if (diff < 0) {
                return false;
            } else {
                pos = dequeue_pos_.load(std::memory_order_relaxed);
            }
        }

        item = std::move(cell->data);
        cell->sequence.store(pos + MASK + 1, std::memory_order_release);
        return true;
    }

private:
    static constexpr size_t MASK = Capacity - 1;

    struct Cell {
        std::atomic<size_t> sequence;
        T data;
    };

    alignas(detail::CACHE_LINE_SIZE) std::array<Cell, Capacity> cells_;
    alignas(detail::CACHE_LINE_SIZE) std::atomic<size_t> enqueue_pos_{0};
    alignas(detail::CACHE_LINE_SIZE) std::atomic<size_t> dequeue_pos_{0};
};

} // namespace hft
