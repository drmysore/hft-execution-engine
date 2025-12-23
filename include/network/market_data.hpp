/**
 * HFT Execution Engine - Market Data Handler
 *
 * High-throughput market data processing with support for
 * multiple feed protocols (ITCH, OUCH, FIX, proprietary).
 *
 * Author: Dr. Supreeth Mysore
 * License: Proprietary
 */

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/order_book.hpp"

namespace hft {

enum class FeedProtocol : uint8_t {
    ITCH_50,
    OUCH_42,
    FIX_44,
    FIX_50,
    SBE,
    Proprietary
};

enum class MarketDataType : uint8_t {
    Trade,
    Quote,
    OrderAdd,
    OrderModify,
    OrderDelete,
    OrderExecute,
    AuctionUpdate,
    Imbalance,
    Status
};

struct alignas(64) MarketDataEvent {
    MarketDataType type;
    Symbol symbol;
    Timestamp timestamp;
    Timestamp exchange_timestamp;
    uint64_t sequence_number;

    union {
        struct {
            Price price;
            Quantity quantity;
            Side side;
        } trade;

        struct {
            Price bid_price;
            Quantity bid_size;
            Price ask_price;
            Quantity ask_size;
        } quote;

        struct {
            OrderId order_id;
            Price price;
            Quantity quantity;
            Side side;
        } order;
    } data;

    [[nodiscard]] uint64_t latency_ns() const noexcept {
        return timestamp - exchange_timestamp;
    }
};

struct ExecutionReport {
    OrderId order_id;
    OrderId client_order_id;
    Symbol symbol;
    OrderStatus status;
    Price executed_price;
    Quantity executed_quantity;
    Quantity remaining_quantity;
    Timestamp timestamp;
    std::string text;
};

using MarketDataCallback = std::function<void(const MarketDataEvent&)>;
using ExecutionCallback = std::function<void(const ExecutionReport&)>;

class MarketDataHandler {
public:
    explicit MarketDataHandler(FeedProtocol protocol);
    virtual ~MarketDataHandler() = default;

    MarketDataHandler(const MarketDataHandler&) = delete;
    MarketDataHandler& operator=(const MarketDataHandler&) = delete;

    virtual bool connect(const std::string& host, uint16_t port) = 0;
    virtual void disconnect() = 0;
    virtual void subscribe(const std::vector<Symbol>& symbols) = 0;
    virtual void unsubscribe(const std::vector<Symbol>& symbols) = 0;

    void set_callback(MarketDataCallback callback) {
        callback_ = std::move(callback);
    }

    [[nodiscard]] bool is_connected() const noexcept {
        return connected_.load(std::memory_order_acquire);
    }

    [[nodiscard]] uint64_t messages_received() const noexcept {
        return messages_received_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] uint64_t bytes_received() const noexcept {
        return bytes_received_.load(std::memory_order_relaxed);
    }

protected:
    virtual void parse_message(const uint8_t* data, size_t len) = 0;

    void dispatch_event(const MarketDataEvent& event) {
        if (callback_) {
            callback_(event);
        }
        messages_received_.fetch_add(1, std::memory_order_relaxed);
    }

    FeedProtocol protocol_;
    MarketDataCallback callback_;
    std::atomic<bool> connected_{false};
    std::atomic<uint64_t> messages_received_{0};
    std::atomic<uint64_t> bytes_received_{0};
};

class ITCHHandler final : public MarketDataHandler {
public:
    ITCHHandler() : MarketDataHandler(FeedProtocol::ITCH_50) {}

    bool connect(const std::string& host, uint16_t port) override;
    void disconnect() override;
    void subscribe(const std::vector<Symbol>& symbols) override;
    void unsubscribe(const std::vector<Symbol>& symbols) override;

private:
    void parse_message(const uint8_t* data, size_t len) override;

    void handle_add_order(const uint8_t* data);
    void handle_order_executed(const uint8_t* data);
    void handle_order_cancel(const uint8_t* data);
    void handle_order_replace(const uint8_t* data);
    void handle_trade(const uint8_t* data);
    void handle_stock_directory(const uint8_t* data);

    int socket_fd_{-1};
    std::unordered_map<std::string, Symbol> symbol_map_;
};

class FIXHandler final : public MarketDataHandler {
public:
    explicit FIXHandler(bool is_fix50 = true)
        : MarketDataHandler(is_fix50 ? FeedProtocol::FIX_50 : FeedProtocol::FIX_44) {}

    bool connect(const std::string& host, uint16_t port) override;
    void disconnect() override;
    void subscribe(const std::vector<Symbol>& symbols) override;
    void unsubscribe(const std::vector<Symbol>& symbols) override;

    void set_credentials(const std::string& sender_comp_id,
                         const std::string& target_comp_id,
                         const std::string& password);

    bool send_order(const Order& order);
    bool cancel_order(OrderId order_id);

    void set_execution_callback(ExecutionCallback callback) {
        exec_callback_ = std::move(callback);
    }

private:
    void parse_message(const uint8_t* data, size_t len) override;

    void handle_market_data_snapshot(const std::string& msg);
    void handle_market_data_incremental(const std::string& msg);
    void handle_execution_report(const std::string& msg);
    void handle_order_cancel_reject(const std::string& msg);

    void send_logon();
    void send_heartbeat();
    void send_market_data_request(const std::vector<Symbol>& symbols, bool subscribe);

    [[nodiscard]] std::string build_header(const std::string& msg_type);
    [[nodiscard]] std::string calculate_checksum(const std::string& msg);

    int socket_fd_{-1};
    std::string sender_comp_id_;
    std::string target_comp_id_;
    std::string password_;
    std::atomic<uint64_t> msg_seq_num_{1};
    ExecutionCallback exec_callback_;
};

class DPDKMarketDataHandler final : public MarketDataHandler {
public:
    struct DPDKConfig {
        std::string pci_address;
        int num_rx_queues{4};
        int num_tx_queues{2};
        size_t rx_ring_size{4096};
        size_t tx_ring_size{4096};
        bool promiscuous_mode{true};
    };

    explicit DPDKMarketDataHandler(const DPDKConfig& config);
    ~DPDKMarketDataHandler() override;

    bool connect(const std::string& host, uint16_t port) override;
    void disconnect() override;
    void subscribe(const std::vector<Symbol>& symbols) override;
    void unsubscribe(const std::vector<Symbol>& symbols) override;

    void start_polling();
    void stop_polling();

private:
    void parse_message(const uint8_t* data, size_t len) override;
    void poll_loop();

    DPDKConfig config_;
    std::atomic<bool> polling_{false};
    uint16_t port_id_{0};
};

} // namespace hft
