# HFT Execution Engine

A high-performance, ultra-low latency execution engine designed for high-frequency trading operations. This system achieves sub-microsecond order routing with kernel bypass networking and lock-free data structures.

## Architecture Overview

The engine implements a fully asynchronous, event-driven architecture optimized for deterministic latency profiles:

```
Market Data Feed -> Ring Buffer -> Strategy Engine -> Order Router -> Exchange Gateway
                        |               |                  |
                   Lock-free        SIMD Ops           DPDK/io_uring
```

## Key Features

- **Ultra-Low Latency**: Sub-microsecond tick-to-trade latency using kernel bypass (DPDK/io_uring)
- **Lock-Free Architecture**: Wait-free queues and atomic operations for zero contention
- **SIMD Optimization**: AVX-512 vectorized calculations for order book management
- **Memory Management**: Custom allocators with huge pages and NUMA-aware placement
- **Co-location Ready**: Optimized for exchange proximity hosting environments

## Performance Benchmarks

| Metric | Value |
|--------|-------|
| Tick-to-Trade Latency (p50) | 0.8 microseconds |
| Tick-to-Trade Latency (p99) | 1.2 microseconds |
| Order Book Updates/sec | 12M+ |
| Throughput | 2.1M orders/second |
| Memory Footprint | 48MB resident |

## Technical Stack

- **Core Engine**: C++20 with coroutines
- **Networking**: DPDK 23.11, io_uring, custom TCP stack
- **Serialization**: FlatBuffers, SBE (Simple Binary Encoding)
- **Python Bindings**: pybind11 for strategy development
- **Build System**: CMake 3.28+, Ninja
- **Profiling**: perf, Intel VTune, custom instrumentation

## System Requirements

- Linux kernel 5.15+ with io_uring support
- Intel Xeon Scalable (Ice Lake or newer) or AMD EPYC
- Mellanox ConnectX-6 or Intel E810 NICs
- 64GB+ RAM with huge pages enabled
- NVMe storage for tick data persistence

## Building

```bash
# Configure with DPDK support
cmake -B build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DENABLE_DPDK=ON \
    -DENABLE_AVX512=ON \
    -DENABLE_HUGE_PAGES=ON

# Build
cmake --build build -j$(nproc)

# Run benchmarks
./build/benchmarks/latency_benchmark
```

## Configuration

The engine uses YAML configuration with runtime hot-reloading:

```yaml
engine:
  core_affinity: [2, 4, 6, 8]
  huge_pages: true
  numa_node: 0

network:
  interface: "enp1s0f0"
  dpdk_enabled: true
  ring_buffer_size: 1048576

execution:
  max_orders_per_second: 50000
  risk_check_enabled: true
  latency_target_us: 1.0
```

## Module Structure

```
src/
  core/           # Order book, matching engine, event loop
  network/        # DPDK handlers, TCP stack, market data parsers
  strategy/       # Strategy interface, signal processing
  risk/           # Pre-trade risk checks, position management
  utils/          # Lock-free structures, memory allocators

python/
  hft_engine/     # Python bindings for strategy development
```

## Usage Example

```cpp
#include <hft/engine.hpp>
#include <hft/strategy.hpp>

class MomentumStrategy : public hft::Strategy {
public:
    void on_market_data(const hft::MarketData& md) override {
        auto signal = compute_momentum(md);
        if (signal > threshold_) {
            auto order = create_order(md.symbol, hft::Side::Buy, md.ask_price);
            engine_->submit(order);
        }
    }
};

int main() {
    hft::Engine engine("config/production.yaml");
    engine.register_strategy<MomentumStrategy>();
    engine.run();
}
```

## Python Strategy Development

```python
from hft_engine import Engine, Strategy, Side

class StatArbStrategy(Strategy):
    def __init__(self, pairs: list[tuple[str, str]]):
        self.pairs = pairs
        self.zscore_threshold = 2.0

    def on_market_data(self, md):
        for sym_a, sym_b in self.pairs:
            spread = self.get_spread(sym_a, sym_b)
            zscore = self.calculate_zscore(spread)

            if zscore > self.zscore_threshold:
                self.submit_order(sym_a, Side.SELL, self.get_ask(sym_a))
                self.submit_order(sym_b, Side.BUY, self.get_bid(sym_b))

if __name__ == "__main__":
    engine = Engine("config/strategy.yaml")
    strategy = StatArbStrategy([("AAPL", "MSFT"), ("GOOG", "META")])
    engine.run(strategy)
```

## License

Proprietary - All Rights Reserved

## Author

Dr. Supreeth Mysore

## Citation

If you use this work in academic research, please cite:

```bibtex
@software{mysore2024hft,
  author = {Mysore, Supreeth},
  title = {HFT Execution Engine: Ultra-Low Latency Trading Infrastructure},
  year = {2024},
  publisher = {GitHub},
  url = {https://github.com/supreethlab/hft-execution-engine}
}
```
