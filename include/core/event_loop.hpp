/**
 * HFT Execution Engine - High-Performance Event Loop
 *
 * Lock-free event loop with io_uring integration for
 * sub-microsecond event processing latency.
 *
 * Author: Dr. Supreeth Mysore
 * License: Proprietary
 */

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

#include "core/spsc_queue.hpp"

namespace hft {

enum class EventType : uint8_t {
    MarketData,
    OrderSubmit,
    OrderCancel,
    OrderModify,
    ExecutionReport,
    Timer,
    NetworkIO,
    Shutdown
};

struct alignas(64) Event {
    EventType type;
    uint64_t timestamp;
    uint64_t sequence_number;
    void* data;
    size_t data_size;
    std::function<void()> callback;
};

class EventLoop {
public:
    static constexpr size_t DEFAULT_QUEUE_SIZE = 1 << 20;
    static constexpr size_t MAX_EVENTS_PER_BATCH = 256;

    explicit EventLoop(size_t queue_size = DEFAULT_QUEUE_SIZE);
    ~EventLoop();

    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    void start(int core_id = -1);
    void stop() noexcept;

    [[nodiscard]] bool is_running() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

    template<typename F>
    bool post(EventType type, F&& callback) noexcept {
        Event event{
            .type = type,
            .timestamp = current_timestamp(),
            .sequence_number = sequence_++,
            .data = nullptr,
            .data_size = 0,
            .callback = std::forward<F>(callback)
        };
        return event_queue_.try_push(event);
    }

    template<typename F>
    bool post_with_data(EventType type, void* data, size_t size, F&& callback) noexcept {
        Event event{
            .type = type,
            .timestamp = current_timestamp(),
            .sequence_number = sequence_++,
            .data = data,
            .data_size = size,
            .callback = std::forward<F>(callback)
        };
        return event_queue_.try_push(event);
    }

    void add_timer(uint64_t interval_ns, std::function<void()> callback);
    void remove_timer(uint64_t timer_id);

    [[nodiscard]] uint64_t events_processed() const noexcept {
        return events_processed_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] uint64_t avg_latency_ns() const noexcept {
        auto count = events_processed_.load(std::memory_order_relaxed);
        if (count == 0) return 0;
        return total_latency_ns_.load(std::memory_order_relaxed) / count;
    }

private:
    void run_loop();
    void process_events();
    void process_timers();
    void pin_to_core(int core_id);

    [[nodiscard]] static uint64_t current_timestamp() noexcept {
        uint32_t lo, hi;
        asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
        return (static_cast<uint64_t>(hi) << 32) | lo;
    }

    SPSCQueue<Event> event_queue_;
    std::atomic<bool> running_{false};
    std::atomic<uint64_t> sequence_{0};
    std::atomic<uint64_t> events_processed_{0};
    std::atomic<uint64_t> total_latency_ns_{0};

    std::unique_ptr<std::thread> worker_thread_;

    struct Timer {
        uint64_t id;
        uint64_t interval_ns;
        uint64_t next_trigger;
        std::function<void()> callback;
    };
    std::vector<Timer> timers_;
    std::atomic<uint64_t> next_timer_id_{0};
};

} // namespace hft
