# Architecture & 10x Scalability Analysis

## 1. Numeric Precision Architecture (`10^12` Fixed-Point `__int128`)

Binary floating-point (`double`) cannot represent base-10 coupon rates (`0.05`, `0.0625`), `1/10000` basis points, or decimal monetary amounts without IEEE-754 representation drift. The core financial engine therefore uses `yubi::pricing::Decimal` (`src/pricing/decimal.hpp`), backed by signed 128-bit integers (`__int128`) scaled by $10^{12}$:

- **Deleted `double` constructors/assignments**: Prevents implicit binary float contamination in authoritative pricing paths.
- **256-bit intermediate arithmetic**: `mul` and `div` promote products and numerators to 256-bit unsigned magnitude (`uint128_t` hi/lo limbs) before scaling and applying one of 7 explicit `RoundingMode` strategies (`HalfEven`, `HalfUp`, `HalfDown`, `Up`, `Down`, `Ceiling`, `Floor`).
- **Deterministic fixed-point transcendental math**: `decimal_exp`, `decimal_ln`, and `decimal_pow` (`src/pricing/decimal_math.cpp`) compute Taylor/range-reduced approximations in 18-digit (`10^18`) `__int128` fixed point without `std::exp`/`std::pow`, guaranteeing bit-for-bit identical pricing across CPUs and compilers.
- **Independent 50-digit reference validation**: `ReferenceValidator` (`src/pricing/reference_validator.cpp`) verifies `Decimal` outputs against `Boost.Multiprecision` `cpp_dec_float_50`.

## 2. Layered Modular Design

1. **Core Domain (`yubi_pricing_core`, `yubi_day_count`, `yubi_cashflow`, `yubi_market_data`, `yubi_pricing_engine`, `yubi_risk`)**: Pure deterministic C++20 libraries with zero dependency on Drogon HTTP, PostgreSQL, or Redis.
2. **Concurrency & Backpressure (`yubi_concurrency`)**: `BoundedWorkerPool` uses a fixed worker vector, bounded FIFO queue, `CancellationToken` deadlines, `on_cancel` cleanup callbacks, exception isolation, and non-blocking `QueueFull` rejection. `BulkPricingCoordinator` shards batches (`batch_size`), enforces `max_items_per_request`, isolates per-item exceptions, and supports in-process `idempotency_key` deduplication.
3. **Persistence & Look-Aside Cache (`yubi_database`)**:
   - **PostgreSQL (`PostgresRepository`)**: Bounded RAII connection pool (`PgConnectionPool`), prepared statements, transactional migrations across 9 tables (`bonds`, `market_data_snapshots`, `market_data`, `yield_curves`, `pricing_requests`, `pricing_results`, `cash_flows`, `benchmark_runs`, `system_audit_logs`).
   - **Redis (`RedisPricingCache`)**: Non-authoritative look-aside cache with SHA-256 deterministic keys encoding `bond_id`, `canonical_terms`, `pricing_date`, `snapshot_id`, `snapshot_version`, `rate_or_curve_id`, `yield_curve_version`, `conventions`, `rounding`, and `engine_version`. Unreachable Redis opens a cooldown circuit breaker and falls back cleanly to cache-miss.
4. **REST API & Telemetry (`yubi_api`, `yubi_server`)**: Async Drogon HTTP server exposing `/api/v1/*`, `/health`, and Prometheus `/metrics`, enforcing payload byte limits, request IDs (`X-Request-Id`), and `503` + `Retry-After` on queue saturation.

## 3. 10x Scalability Bottleneck & Evolution Plan

- **Current Single-Node Capacity**: Measured Google Benchmark throughput on 8-core Apple Silicon reaches ~332k flat-rate valuations/sec single-threaded and **10,000 mixed bonds in 84.9 ms** (~117.8k bonds/sec wall-clock) via `BoundedWorkerPool`.
- **Primary Bottlenecks at 10x Scale (100k+ concurrent valuations / large portfolios)**:
  1. **PostgreSQL single-writer serialization** on `pricing_results` and `cash_flows` during huge bulk runs.
  2. **Per-process `BoundedWorkerPool` & single Redis instance** memory/CPU saturation.
  3. **JSON payload serialization overhead** for 10,000-item HTTP responses (`nlohmann::json` DOM allocation).
- **Mitigations for 10x Scale**:
  - **Horizontal stateless API + Worker Sharding**: Place multiple `yubi_server` pods behind an L7 load balancer; route large async bulk jobs to dedicated worker queues backed by Redis Streams / Kafka.
  - **PostgreSQL Partitioning & Batch COPY**: Partition `pricing_results` and `system_audit_logs` by `pricing_date` / `created_at` month and use `pqxx::stream_to` (`COPY`) instead of row-by-row `INSERT`s for bulk persistence.
  - **Streaming JSON / Binary Protobuf Internal RPC**: Stream `BulkJobResult` items directly rather than buffering full DOM trees.
  - **Read-Through Redis Cluster**: Shard keys by `yubi:price:v1:{bond_id}:...` hash tags across Redis Cluster nodes with read replicas.

