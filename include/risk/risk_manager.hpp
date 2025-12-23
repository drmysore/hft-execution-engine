/**
 * HFT Execution Engine - Real-Time Risk Management
 *
 * Pre-trade and post-trade risk controls with configurable
 * limits and circuit breakers for automated trading safety.
 *
 * Author: Dr. Supreeth Mysore
 * License: Proprietary
 */

#pragma once

#include <atomic>
#include <chrono>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "core/order_book.hpp"

namespace hft {

struct RiskLimits {
    double max_position_value{10000000.0};
    double max_order_value{100000.0};
    double max_daily_loss{500000.0};
    double max_drawdown_pct{5.0};
    uint64_t max_orders_per_second{1000};
    uint64_t max_messages_per_second{10000};
    double max_notional_per_symbol{1000000.0};
    int max_open_orders{1000};
    double var_limit_99{1000000.0};
};

struct RiskMetrics {
    std::atomic<double> total_pnl{0.0};
    std::atomic<double> daily_pnl{0.0};
    std::atomic<double> max_drawdown{0.0};
    std::atomic<double> current_var{0.0};
    std::atomic<uint64_t> orders_today{0};
    std::atomic<uint64_t> orders_this_second{0};
    std::atomic<uint64_t> messages_this_second{0};
    std::atomic<int> open_orders{0};
    std::atomic<double> total_exposure{0.0};
};

enum class RiskCheckResult : uint8_t {
    Passed,
    PositionLimitBreached,
    OrderSizeLimitBreached,
    DailyLossLimitBreached,
    DrawdownLimitBreached,
    RateLimitBreached,
    MessageRateLimitBreached,
    OpenOrderLimitBreached,
    VaRLimitBreached,
    SymbolNotionalLimitBreached,
    CircuitBreakerTripped,
    MarketHalted
};

struct RiskCheckResponse {
    RiskCheckResult result;
    std::string message;

    [[nodiscard]] bool passed() const noexcept {
        return result == RiskCheckResult::Passed;
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return passed();
    }
};

class RiskManager {
public:
    explicit RiskManager(const RiskLimits& limits);
    ~RiskManager() = default;

    RiskManager(const RiskManager&) = delete;
    RiskManager& operator=(const RiskManager&) = delete;

    [[nodiscard]] RiskCheckResponse pre_trade_check(const Order& order) noexcept;

    void on_order_submitted(const Order& order);
    void on_order_filled(OrderId order_id, Price price, Quantity qty);
    void on_order_cancelled(OrderId order_id);
    void on_order_rejected(OrderId order_id);

    void update_position(Symbol symbol, double quantity, double avg_price);
    void update_pnl(Symbol symbol, double realized_pnl, double unrealized_pnl);

    void set_limits(const RiskLimits& limits);
    [[nodiscard]] const RiskLimits& limits() const noexcept { return limits_; }
    [[nodiscard]] const RiskMetrics& metrics() const noexcept { return metrics_; }

    void enable_circuit_breaker(bool enabled) noexcept {
        circuit_breaker_enabled_.store(enabled, std::memory_order_release);
    }

    void trip_circuit_breaker(const std::string& reason);
    void reset_circuit_breaker();

    [[nodiscard]] bool is_circuit_breaker_tripped() const noexcept {
        return circuit_breaker_tripped_.load(std::memory_order_acquire);
    }

    void reset_daily_counters();
    void update_var(double new_var);

    [[nodiscard]] double calculate_portfolio_var(double confidence = 0.99) const;
    [[nodiscard]] double calculate_expected_shortfall(double confidence = 0.99) const;

private:
    [[nodiscard]] bool check_position_limit(const Order& order) const noexcept;
    [[nodiscard]] bool check_order_size_limit(const Order& order) const noexcept;
    [[nodiscard]] bool check_daily_loss_limit() const noexcept;
    [[nodiscard]] bool check_drawdown_limit() const noexcept;
    [[nodiscard]] bool check_rate_limit() noexcept;
    [[nodiscard]] bool check_message_rate_limit() noexcept;
    [[nodiscard]] bool check_open_order_limit() const noexcept;
    [[nodiscard]] bool check_var_limit() const noexcept;
    [[nodiscard]] bool check_symbol_notional_limit(const Order& order) const noexcept;

    void update_rate_counters();

    RiskLimits limits_;
    RiskMetrics metrics_;

    std::atomic<bool> circuit_breaker_enabled_{true};
    std::atomic<bool> circuit_breaker_tripped_{false};
    std::string circuit_breaker_reason_;

    struct PositionInfo {
        double quantity{0.0};
        double avg_price{0.0};
        double notional{0.0};
        double unrealized_pnl{0.0};
    };

    mutable std::mutex positions_mutex_;
    std::unordered_map<Symbol, PositionInfo> positions_;

    mutable std::mutex orders_mutex_;
    std::unordered_map<OrderId, Order> open_orders_;

    std::chrono::steady_clock::time_point last_rate_check_;
    std::chrono::steady_clock::time_point trading_day_start_;

    double peak_equity_{0.0};
    std::vector<double> return_history_;
};

class VaRCalculator {
public:
    enum class Method {
        Historical,
        Parametric,
        MonteCarlo
    };

    explicit VaRCalculator(Method method = Method::Historical,
                           size_t lookback = 252);

    void add_return(double daily_return);
    void set_portfolio_value(double value);

    [[nodiscard]] double calculate_var(double confidence = 0.99) const;
    [[nodiscard]] double calculate_es(double confidence = 0.99) const;
    [[nodiscard]] double calculate_cvar(double confidence = 0.99) const;

private:
    [[nodiscard]] double historical_var(double confidence) const;
    [[nodiscard]] double parametric_var(double confidence) const;
    [[nodiscard]] double monte_carlo_var(double confidence) const;

    Method method_;
    size_t lookback_;
    double portfolio_value_{0.0};
    std::vector<double> returns_;
};

class GreeksCalculator {
public:
    struct Greeks {
        double delta{0.0};
        double gamma{0.0};
        double vega{0.0};
        double theta{0.0};
        double rho{0.0};
    };

    [[nodiscard]] static Greeks calculate_option_greeks(
        double spot, double strike, double rate,
        double volatility, double time_to_expiry, bool is_call);

    [[nodiscard]] static double calculate_portfolio_delta(
        const std::vector<std::pair<double, Greeks>>& positions);

    [[nodiscard]] static double calculate_portfolio_gamma(
        const std::vector<std::pair<double, Greeks>>& positions);

private:
    [[nodiscard]] static double norm_cdf(double x);
    [[nodiscard]] static double norm_pdf(double x);
};

} // namespace hft
