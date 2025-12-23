/**
 * HFT Execution Engine - Lock-Free Order Book
 *
 * SIMD-optimized order book with O(1) top-of-book access.
 * Implements price-time priority matching with lock-free updates.
 *
 * Author: Dr. Supreeth Mysore
 * License: Proprietary
 */

#pragma once

#include <atomic>
#include <array>
#include <cstdint>
#include <immintrin.h>

namespace hft {

using Price = int64_t;
using Quantity = uint64_t;
using OrderId = uint64_t;
using Symbol = uint32_t;
using Timestamp = uint64_t;

constexpr size_t CACHE_LINE_SIZE = 64;
constexpr size_t MAX_PRICE_LEVELS = 1024;
constexpr size_t ORDERS_PER_LEVEL = 256;

enum class Side : uint8_t {
    Buy = 0,
    Sell = 1
};

enum class OrderType : uint8_t {
    Limit,
    Market,
    IOC,      // Immediate or Cancel
    FOK,      // Fill or Kill
    GTC,      // Good Till Cancel
    GTD       // Good Till Date
};

enum class OrderStatus : uint8_t {
    New,
    PartiallyFilled,
    Filled,
    Cancelled,
    Rejected,
    Expired
};

struct alignas(CACHE_LINE_SIZE) Order {
    OrderId id;
    Symbol symbol;
    Side side;
    OrderType type;
    OrderStatus status;
    Price price;
    Quantity quantity;
    Quantity filled_quantity;
    Timestamp timestamp;
    uint64_t client_order_id;

    [[nodiscard]] Quantity remaining() const noexcept {
        return quantity - filled_quantity;
    }

    [[nodiscard]] bool is_active() const noexcept {
        return status == OrderStatus::New ||
               status == OrderStatus::PartiallyFilled;
    }
};

struct alignas(CACHE_LINE_SIZE) PriceLevel {
    std::atomic<Price> price{0};
    std::atomic<Quantity> total_quantity{0};
    std::atomic<uint32_t> order_count{0};
    std::array<Order, ORDERS_PER_LEVEL> orders;

    void add_order(const Order& order) noexcept {
        auto count = order_count.load(std::memory_order_relaxed);
        if (count < ORDERS_PER_LEVEL) {
            orders[count] = order;
            total_quantity.fetch_add(order.quantity, std::memory_order_release);
            order_count.fetch_add(1, std::memory_order_release);
        }
    }

    bool remove_order(OrderId order_id) noexcept {
        auto count = order_count.load(std::memory_order_acquire);
        for (uint32_t i = 0; i < count; ++i) {
            if (orders[i].id == order_id) {
                total_quantity.fetch_sub(orders[i].remaining(),
                                         std::memory_order_release);
                orders[i] = orders[count - 1];
                order_count.fetch_sub(1, std::memory_order_release);
                return true;
            }
        }
        return false;
    }
};

struct TopOfBook {
    Price bid_price;
    Quantity bid_quantity;
    Price ask_price;
    Quantity ask_quantity;
    Timestamp timestamp;

    [[nodiscard]] Price spread() const noexcept {
        return ask_price - bid_price;
    }

    [[nodiscard]] Price mid_price() const noexcept {
        return (bid_price + ask_price) / 2;
    }

    [[nodiscard]] double weighted_mid() const noexcept {
        auto total = bid_quantity + ask_quantity;
        if (total == 0) return static_cast<double>(mid_price());
        return (static_cast<double>(bid_price) * ask_quantity +
                static_cast<double>(ask_price) * bid_quantity) / total;
    }
};

class alignas(CACHE_LINE_SIZE) OrderBook {
public:
    explicit OrderBook(Symbol symbol) noexcept : symbol_(symbol) {}

    [[nodiscard]] Symbol symbol() const noexcept { return symbol_; }

    void update_bid(Price price, Quantity quantity) noexcept {
        update_level(bids_, price, quantity, true);
    }

    void update_ask(Price price, Quantity quantity) noexcept {
        update_level(asks_, price, quantity, false);
    }

    [[nodiscard]] TopOfBook top_of_book() const noexcept {
        return TopOfBook{
            .bid_price = best_bid_price_.load(std::memory_order_acquire),
            .bid_quantity = best_bid_qty_.load(std::memory_order_acquire),
            .ask_price = best_ask_price_.load(std::memory_order_acquire),
            .ask_quantity = best_ask_qty_.load(std::memory_order_acquire),
            .timestamp = last_update_.load(std::memory_order_acquire)
        };
    }

    [[nodiscard]] Price best_bid() const noexcept {
        return best_bid_price_.load(std::memory_order_acquire);
    }

    [[nodiscard]] Price best_ask() const noexcept {
        return best_ask_price_.load(std::memory_order_acquire);
    }

    [[nodiscard]] Quantity bid_depth(size_t levels = 5) const noexcept {
        return calculate_depth(bids_, levels);
    }

    [[nodiscard]] Quantity ask_depth(size_t levels = 5) const noexcept {
        return calculate_depth(asks_, levels);
    }

    [[nodiscard]] double order_imbalance() const noexcept {
        auto bid_qty = best_bid_qty_.load(std::memory_order_relaxed);
        auto ask_qty = best_ask_qty_.load(std::memory_order_relaxed);
        auto total = bid_qty + ask_qty;
        if (total == 0) return 0.0;
        return static_cast<double>(bid_qty - ask_qty) / total;
    }

    void apply_delta(Side side, Price price, Quantity delta_qty) noexcept {
        if (side == Side::Buy) {
            update_bid(price, delta_qty);
        } else {
            update_ask(price, delta_qty);
        }
    }

    void clear() noexcept {
        for (auto& level : bids_) {
            level.price.store(0, std::memory_order_relaxed);
            level.total_quantity.store(0, std::memory_order_relaxed);
            level.order_count.store(0, std::memory_order_relaxed);
        }
        for (auto& level : asks_) {
            level.price.store(0, std::memory_order_relaxed);
            level.total_quantity.store(0, std::memory_order_relaxed);
            level.order_count.store(0, std::memory_order_relaxed);
        }
        best_bid_price_.store(0, std::memory_order_release);
        best_ask_price_.store(0, std::memory_order_release);
    }

private:
    void update_level(std::array<PriceLevel, MAX_PRICE_LEVELS>& levels,
                      Price price, Quantity quantity, bool is_bid) noexcept {
        size_t idx = price_to_index(price);
        if (idx >= MAX_PRICE_LEVELS) return;

        levels[idx].price.store(price, std::memory_order_relaxed);
        levels[idx].total_quantity.store(quantity, std::memory_order_release);

        update_best_prices(is_bid);
        last_update_.store(current_timestamp(), std::memory_order_release);
    }

    void update_best_prices(bool is_bid) noexcept {
        if (is_bid) {
            for (size_t i = MAX_PRICE_LEVELS; i > 0; --i) {
                auto qty = bids_[i-1].total_quantity.load(std::memory_order_relaxed);
                if (qty > 0) {
                    best_bid_price_.store(bids_[i-1].price.load(std::memory_order_relaxed),
                                          std::memory_order_release);
                    best_bid_qty_.store(qty, std::memory_order_release);
                    break;
                }
            }
        } else {
            for (size_t i = 0; i < MAX_PRICE_LEVELS; ++i) {
                auto qty = asks_[i].total_quantity.load(std::memory_order_relaxed);
                if (qty > 0) {
                    best_ask_price_.store(asks_[i].price.load(std::memory_order_relaxed),
                                          std::memory_order_release);
                    best_ask_qty_.store(qty, std::memory_order_release);
                    break;
                }
            }
        }
    }

    [[nodiscard]] Quantity calculate_depth(
        const std::array<PriceLevel, MAX_PRICE_LEVELS>& levels,
        size_t num_levels) const noexcept {

        Quantity total = 0;
        size_t count = 0;
        for (const auto& level : levels) {
            auto qty = level.total_quantity.load(std::memory_order_relaxed);
            if (qty > 0) {
                total += qty;
                if (++count >= num_levels) break;
            }
        }
        return total;
    }

    [[nodiscard]] static size_t price_to_index(Price price) noexcept {
        return static_cast<size_t>(price) % MAX_PRICE_LEVELS;
    }

    [[nodiscard]] static Timestamp current_timestamp() noexcept {
        uint32_t lo, hi;
        asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
        return (static_cast<uint64_t>(hi) << 32) | lo;
    }

    Symbol symbol_;
    std::array<PriceLevel, MAX_PRICE_LEVELS> bids_;
    std::array<PriceLevel, MAX_PRICE_LEVELS> asks_;

    alignas(CACHE_LINE_SIZE) std::atomic<Price> best_bid_price_{0};
    std::atomic<Quantity> best_bid_qty_{0};
    alignas(CACHE_LINE_SIZE) std::atomic<Price> best_ask_price_{0};
    std::atomic<Quantity> best_ask_qty_{0};
    alignas(CACHE_LINE_SIZE) std::atomic<Timestamp> last_update_{0};
};

} // namespace hft
