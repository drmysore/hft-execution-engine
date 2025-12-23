/**
 * HFT Execution Engine - Core Engine Interface
 *
 * High-performance trading engine with sub-microsecond latency.
 * Implements lock-free event processing with DPDK networking.
 *
 * Author: Dr. Supreeth Mysore
 * License: Proprietary
 */

#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <vector>
#include <functional>
#include <expected>

#include "core/order_book.hpp"
#include "core/event_loop.hpp"
#include "network/market_data.hpp"
#include "strategy/strategy_base.hpp"
#include "risk/risk_manager.hpp"

namespace hft {

enum class EngineState : uint8_t {
    Uninitialized,
    Initializing,
    Ready,
    Running,
    Stopping,
    Stopped,
    Error
};

struct EngineConfig {
    std::vector<int> core_affinity;
    bool huge_pages_enabled{true};
    int numa_node{0};
    size_t ring_buffer_size{1 << 20};
    bool dpdk_enabled{true};
    std::string config_path;
};

struct EngineMetrics {
    std::atomic<uint64_t> orders_submitted{0};
    std::atomic<uint64_t> orders_filled{0};
    std::atomic<uint64_t> orders_rejected{0};
    std::atomic<uint64_t> market_data_events{0};
    std::atomic<uint64_t> latency_sum_ns{0};
    std::atomic<uint64_t> latency_count{0};

    [[nodiscard]] double avg_latency_us() const noexcept {
        auto count = latency_count.load(std::memory_order_relaxed);
        if (count == 0) return 0.0;
        return static_cast<double>(latency_sum_ns.load(std::memory_order_relaxed))
               / (count * 1000.0);
    }
};

class Engine final {
public:
    explicit Engine(const std::string& config_path);
    explicit Engine(const EngineConfig& config);
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    Engine(Engine&&) noexcept;
    Engine& operator=(Engine&&) noexcept;

    [[nodiscard]] std::expected<void, std::string> initialize();
    [[nodiscard]] std::expected<void, std::string> start();
    void stop() noexcept;
    void run();

    template<typename StrategyT, typename... Args>
    void register_strategy(Args&&... args) {
        static_assert(std::is_base_of_v<Strategy, StrategyT>,
                      "StrategyT must derive from Strategy");
        auto strategy = std::make_unique<StrategyT>(std::forward<Args>(args)...);
        strategy->set_engine(this);
        strategies_.push_back(std::move(strategy));
    }

    [[nodiscard]] std::expected<OrderId, std::string>
    submit_order(const Order& order) noexcept;

    [[nodiscard]] std::expected<void, std::string>
    cancel_order(OrderId order_id) noexcept;

    [[nodiscard]] std::expected<void, std::string>
    modify_order(OrderId order_id, Price new_price, Quantity new_qty) noexcept;

    [[nodiscard]] const OrderBook& get_order_book(Symbol symbol) const noexcept;
    [[nodiscard]] const EngineMetrics& metrics() const noexcept { return metrics_; }
    [[nodiscard]] EngineState state() const noexcept {
        return state_.load(std::memory_order_acquire);
    }

    void set_risk_limits(const RiskLimits& limits);
    void enable_circuit_breaker(bool enabled);

private:
    void event_loop_thread();
    void process_market_data(const MarketDataEvent& event);
    void process_execution_report(const ExecutionReport& report);
    void dispatch_to_strategies(const MarketDataEvent& event);

    [[nodiscard]] bool pre_trade_risk_check(const Order& order) const noexcept;
    void record_latency(uint64_t start_ts, uint64_t end_ts) noexcept;

    EngineConfig config_;
    std::atomic<EngineState> state_{EngineState::Uninitialized};
    EngineMetrics metrics_;

    std::unique_ptr<EventLoop> event_loop_;
    std::unique_ptr<MarketDataHandler> market_data_handler_;
    std::unique_ptr<RiskManager> risk_manager_;

    std::vector<std::unique_ptr<Strategy>> strategies_;
    std::unordered_map<Symbol, std::unique_ptr<OrderBook>> order_books_;

    alignas(64) std::atomic<bool> running_{false};
};

namespace detail {
    [[nodiscard]] inline uint64_t rdtsc() noexcept {
        uint32_t lo, hi;
        asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
        return (static_cast<uint64_t>(hi) << 32) | lo;
    }

    [[nodiscard]] inline uint64_t rdtscp() noexcept {
        uint32_t lo, hi, aux;
        asm volatile("rdtscp" : "=a"(lo), "=d"(hi), "=c"(aux));
        return (static_cast<uint64_t>(hi) << 32) | lo;
    }
}

} // namespace hft
