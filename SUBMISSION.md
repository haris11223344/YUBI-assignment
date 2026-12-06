# Problem 1 – High-Precision Bond Pricing Engine

- **Candidate Name**: Haris K Sumesh
- **Institution & Roll ID**: VIT Bhopal (`23BSA10085`)
- **GitHub Repository**: https://github.com/haris11223344/YUBI-assignment
- **Target Commit Hash**: `[PENDING_COMMIT_AFTER_SUBMISSION]`

## 1. Problem Definition
Institutional bond pricing needs exact, repeatable numbers. If two runs or two servers disagree by even a fraction of a cent, settlement, risk reports, and audit logs break. Standard binary `double` arithmetic introduces base-10 rounding drift (`0.1 + 0.2 != 0.3`), which grows across long coupon schedules and yield solvers. At the same time, real desks price thousands of bonds together across different day-count rules, holiday calendars, stub periods, and market snapshots, so the engine must stay fast under load.

## 2. Solution Approach with Use Case
A user or desk service sends bond term sheets (or picks seeded bonds) plus a pricing date, market snapshot ID, and either a flat discount rate or yield curve ID. The engine validates inputs, builds the adjusted cash-flow schedule, computes clean price, dirty price, accrued interest, yield to maturity (YTM), duration, convexity, and DV01, then returns JSON while saving audit records to PostgreSQL and warming Redis. For portfolio runs, `/api/v1/pricing/bulk` splits batches across a bounded C++20 worker pool. I chose a standalone C++20 core (`Decimal`) with optional Redis/PostgreSQL degradation so pricing works deterministically both in full Docker stacks and lightweight evaluation runs.

## 3. User Interface Design
The system provides two interfaces:
- **REST & Telemetry API (`src/api/http_server.cpp`, `docs/openapi.yaml`)**: Drogon async HTTP server exposing `/health`, `/metrics` (Prometheus), `/api/v1/bonds`, `/api/v1/pricing/calculate`, `/api/v1/pricing/bulk`, `/api/v1/pricing/scenarios`, `/api/v1/pricing/elasticity`, and `/api/v1/analytics/performance`.
- **Web Dashboard (`frontend/`)**: A 7-page React + TypeScript + Tailwind + Recharts app (`DashboardPage`, `BondPricingPage`, `PricingResultsPage`, `CashFlowsPage`, `SensitivityPage`, `BulkPricingPage`, `PerformancePage`) built via `vite build` and served behind Nginx in Docker.

## 4. System Architecture & Technical Approach
Pricing math is isolated from I/O across modular CMake targets:
- **Fixed-Point Math (`yubi_pricing_core`)**: `Decimal` stores scaled `__int128` integers at $10^{12}$ precision, using 256-bit intermediate multiply/divide and 7 rounding modes (`HalfEven` default), plus 18-digit fixed-point `decimal_exp`, `decimal_ln`, and `decimal_pow`.
- **Calendars, Day-Count & Schedules (`yubi_day_count`, `yubi_cashflow`)**: Supports `ACT/ACT ICMA`, `ACT/ACT ISDA`, `ACT/360`, `ACT/365F`, and `30/360 US`, with weekend/holiday business-day rolls and regular or irregular front/back stubs.
- **Valuation & Risk (`yubi_pricing_engine`, `yubi_risk`)**: Discounts each future cash flow $CF_i$ by $DF(t_i)$, sums dirty PV, subtracts accrued interest for clean price, and solves YTM via safeguarded Newton-Raphson + bisection.
- **Concurrency & Persistence (`yubi_concurrency`, `yubi_database`)**: `BoundedWorkerPool` caps queue depth and returns HTTP `503` + `Retry-After` on saturation. `RedisPricingCache` uses SHA-256 keys covering bond terms, snapshot/curve versions, and engine version; `PostgresRepository` manages 9 tables via RAII pooling.

## 5. Invariants, Concurrency & Edge Conditions
- **Verified Guarantees**: Strictly monotonic price-vs-rate behavior, `dirty = clean + accrued`, YTM round-trip recovery, linear face-value scaling, bit-identical single-thread vs multi-thread bulk outputs, and parity within `< 1e-8` against 50-digit `Boost.Multiprecision` (`cpp_dec_float_50`) across a 45-case grid. Invalid dates, non-positive target prices, missing curves, and stale snapshots fail explicitly.
- **Automated Tests**: `yubi_unit_tests` (47 passed, 1 live PG/Redis test skipped when unconfigured), `yubi_integration_tests` (4 passed), and `yubi_invariant_and_edge_tests` (13 passed). Debug `ASan`+`UBSan` (with `ASAN_OPTIONS=detect_container_overflow=0` for uninstrumented Conan `libdrogon.a`) and `TSan` on concurrency/DB tests reported zero `yubi::*` errors.
- **Limitations**: Live PG/Redis round-trip was skipped without running DB instances; `k6` and full Docker Compose stack were not executed in this local run.

## 6. Empirical Benchmarks & Performance Metrics
**Environment**: Apple Silicon (`arm64`, 8 CPUs), macOS 26.5.1, Apple Clang 21.0.0 (`-O3` Release), `yubi_benchmarks` (`benchmarks/latest_results.json`) & live `yubi_server` (`YUBI_REDIS_ENABLED=false`):
- `BM_SingleBondFlatRate`: **3,022 ns** (`332.19k bonds/sec`)
- `BM_SingleBondYieldCurve`: **7,658 ns** (`130.64k bonds/sec`)
- `BM_BulkSingleThread/10000`: **309 ms** (`32.37k bonds/sec`)
- `BM_BulkMultiThreadPool/10000`: **96.1 ms** wall (`5.64 ms` CPU)
- `BM_CacheKeyAndWarmLookup/10000`: **60.6 ms** (`166.56k lookups/sec`)
- **Live 10,000-bond HTTP `POST /api/v1/pricing/bulk`**: **302.00 ms** round-trip (`123.60 ms` engine, `10,000` succeeded).
- **Unmeasured**: HTTP P50/P95/P99 latency and RSS/CPU utilization under `k6` (unavailable locally).

## 7. Trade-Off Analysis & Scalability Limits
C++20 with `__int128` avoids JVM GC pauses and binary float drift, though `10^-12` quantization can round near-zero `exp(-10.5)` values by ~`1e-13`. Bounded queues protect tail latency by shedding excess traffic with `503` instead of OOM. At 10x load, single-node Drogon, row-wise Postgres `INSERT`s, and single Redis become bottlenecks; scaling requires stateless `yubi_server` replicas behind L7 load balancing, Redis Cluster, date-partitioned tables, and `pqxx::stream_to` (`COPY`).

## 8. AI Assistance Audit Log
AI coding assistants helped scaffold CMake/Conan files, C++ boilerplate, React pages, and tests. **Genuine Bug Caught**: In `Decimal::pow_int`, `ParityAgainstBoostMultiprecisionCppDecFloat50` failed with `4.4576e-08` error on `$24,464.64` PV (limit `1e-9`) because inverting `1.02625` *before* raising to power 10 amplified `10^-12` quantization error by 10x. Fixed in `src/pricing/decimal.cpp` by computing `1 / base^|exp|` when `|base| >= 1`, dropping error below `1e-11` and passing all Boost parity tests.
