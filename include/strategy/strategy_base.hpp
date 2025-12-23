/**
 * HFT Execution Engine - Strategy Base Interface
 *
 * Abstract base class for implementing trading strategies.
 * Provides event callbacks and order management interface.
 *
 * Author: Dr. Supreeth Mysore
 * License: Proprietary
 */

#pragma once

#include <memory>
#include <string>
#include <vector>
#include <unordered_map>

#include "core/order_book.hpp"
#include "network/market_data.hpp"

namespace hft {

class Engine;

struct StrategyConfig {
    std::string name;
    std::vector<Symbol> symbols;
    double max_position_size{1000000.0};
    double max_order_size{10000.0};
    double max_daily_loss{50000.0};
    bool enabled{true};
};

struct Position {
    Symbol symbol;
    double quantity{0.0};
    double avg_price{0.0};
    double realized_pnl{0.0};
    double unrealized_pnl{0.0};

    [[nodiscard]] double notional() const noexcept {
        return quantity * avg_price;
    }

    [[nodiscard]] double total_pnl() const noexcept {
        return realized_pnl + unrealized_pnl;
    }
};

class Strategy {
public:
    virtual ~Strategy() = default;

    virtual void on_init() {}
    virtual void on_start() {}
    virtual void on_stop() {}

    virtual void on_market_data(const MarketDataEvent& event) = 0;

    virtual void on_order_accepted(OrderId order_id) {}
    virtual void on_order_rejected(OrderId order_id, const std::string& reason) {}
    virtual void on_order_filled(OrderId order_id, Price price, Quantity qty) {}
    virtual void on_order_partially_filled(OrderId order_id, Price price, Quantity qty) {}
    virtual void on_order_cancelled(OrderId order_id) {}

    virtual void on_position_update(const Position& position) {}
    virtual void on_timer(uint64_t timer_id) {}

    void set_engine(Engine* engine) noexcept { engine_ = engine; }
    void set_config(const StrategyConfig& config) { config_ = config; }

    [[nodiscard]] const std::string& name() const noexcept { return config_.name; }
    [[nodiscard]] bool is_enabled() const noexcept { return config_.enabled; }

protected:
    OrderId submit_order(Symbol symbol, Side side, OrderType type,
                         Price price, Quantity quantity);

    bool cancel_order(OrderId order_id);
    bool modify_order(OrderId order_id, Price new_price, Quantity new_qty);

    [[nodiscard]] const OrderBook& get_order_book(Symbol symbol) const;
    [[nodiscard]] TopOfBook get_top_of_book(Symbol symbol) const;

    [[nodiscard]] const Position& get_position(Symbol symbol) const;
    [[nodiscard]] double get_total_pnl() const noexcept;

    uint64_t set_timer(uint64_t interval_ns);
    void cancel_timer(uint64_t timer_id);

    Engine* engine_{nullptr};
    StrategyConfig config_;
    std::unordered_map<Symbol, Position> positions_;
};

class MarketMakingStrategy : public Strategy {
public:
    struct Parameters {
        double spread_bps{5.0};
        double skew_factor{0.1};
        Quantity quote_size{100};
        int quote_levels{3};
        double inventory_limit{10000.0};
    };

    explicit MarketMakingStrategy(const Parameters& params) : params_(params) {}

    void on_market_data(const MarketDataEvent& event) override {
        auto tob = get_top_of_book(event.symbol);
        auto& pos = positions_[event.symbol];

        double inventory_skew = (pos.quantity / params_.inventory_limit) * params_.skew_factor;
        double half_spread = (params_.spread_bps / 10000.0) * tob.mid_price() / 2.0;

        Price bid_price = static_cast<Price>(tob.mid_price() - half_spread * (1.0 + inventory_skew));
        Price ask_price = static_cast<Price>(tob.mid_price() + half_spread * (1.0 - inventory_skew));

        update_quotes(event.symbol, bid_price, ask_price);
    }

private:
    void update_quotes(Symbol symbol, Price bid, Price ask);
    void cancel_stale_orders(Symbol symbol);

    Parameters params_;
    std::unordered_map<Symbol, std::vector<OrderId>> active_orders_;
};

class MomentumStrategy : public Strategy {
public:
    struct Parameters {
        int lookback_ticks{100};
        double entry_threshold{0.001};
        double exit_threshold{0.0005};
        Quantity position_size{1000};
    };

    explicit MomentumStrategy(const Parameters& params) : params_(params) {}

    void on_market_data(const MarketDataEvent& event) override;

private:
    [[nodiscard]] double calculate_momentum(Symbol symbol) const;
    void update_price_history(Symbol symbol, Price price);

    Parameters params_;
    std::unordered_map<Symbol, std::vector<Price>> price_history_;
};

class StatisticalArbitrageStrategy : public Strategy {
public:
    struct Parameters {
        std::vector<std::pair<Symbol, Symbol>> pairs;
        int lookback_period{500};
        double entry_zscore{2.0};
        double exit_zscore{0.5};
        double hedge_ratio{1.0};
    };

    explicit StatisticalArbitrageStrategy(const Parameters& params) : params_(params) {}

    void on_market_data(const MarketDataEvent& event) override;

private:
    [[nodiscard]] double calculate_spread(Symbol sym_a, Symbol sym_b) const;
    [[nodiscard]] double calculate_zscore(double spread, Symbol sym_a, Symbol sym_b) const;
    void update_spread_history(Symbol sym_a, Symbol sym_b, double spread);

    Parameters params_;
    std::unordered_map<uint64_t, std::vector<double>> spread_history_;
};

} // namespace hft
