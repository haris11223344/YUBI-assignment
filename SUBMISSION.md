# Problem 1 – High-Precision Bond Pricing Engine

- **Candidate Name**: Haris K Sumesh
- **Institution & Roll Number**: VIT Bhopal (`23BSA10085`)
- **GitHub Repository**: https://github.com/haris11223344/YUBI-assignment
- **Target Commit Hash**: `0c7806ff3330437eb9e14b3a281e38080ded6388`

## 1. Problem Definition
Fixed-income systems must price bonds accurately and identically on every run. Binary `double` floats drift in base-10 math (`0.1 + 0.2 != 0.3`), causing rounding errors across long coupon schedules, day-count fractions, and yield solvers. Real desks also need stale-safe market snapshots, irregular stub schedules, demand elasticity modeling under yield shifts, and fast batch pricing for thousands of bonds.

## 2. Solution Approach with Use Case
A user submits bond terms (or selects a seeded bond), a pricing date, and a flat rate or yield curve snapshot.
1. The API validates the JSON input and loads the bond and market snapshot.
2. `CashFlowGenerator` builds the coupon schedule using the bond's day-count and holiday rules.
3. `BondPricer` computes clean price, dirty price, accrued interest, YTM, duration, convexity, and DV01 in fixed-point math.
4. For portfolios, `/api/v1/pricing/bulk` splits bonds across a bounded worker pool, saves audit records in PostgreSQL, and caches results in Redis.

## 3. User Interface Design
- **React Dashboard (`frontend/`)**: A 7-page React + TypeScript + Tailwind + Recharts app (`DashboardPage`, `BondPricingPage`, `PricingResultsPage`, `CashFlowsPage`, `SensitivityPage`, `BulkPricingPage`, `PerformancePage`). Users enter bond terms, inspect clean/dirty price and risk cards, view cash-flow tables and price-vs-yield charts, run 10,000-bond batches, and monitor latency.
- **REST & Telemetry API (`src/api/http_server.cpp`)**: Exposes `/health`, `/metrics`, `/api/v1/bonds`, `/api/v1/pricing/calculate`, `/api/v1/pricing/bulk`, `/api/v1/pricing/scenarios`, `/api/v1/pricing/elasticity`, and `/api/v1/analytics/performance`.

## 4. System Architecture & Technical Approach
```mermaid
flowchart TB
  subgraph L1["Layer 1 - User Interface"]
    UI_IN["Bond Config & Inputs"] --> UI_DASH["React Dashboard & Charts"]
  end
  subgraph L2["Layer 2 - API Layer (Drogon C++20)"]
    API_RT["REST Routes & Validation"] --> API_ERR["Response & Error Envelope"]
  end
  subgraph L3["Layer 3 - Core Financial Engine"]
    CORE_IN["Bond Terms & Market Snapshot"] --> CORE_DC["Day-Count & Cash-Flow Generator"]
    CORE_DC --> CORE_VAL["Decimal Valuation & YTM Solver"]
    CORE_VAL --> CORE_RISK["Duration, Convexity, DV01 & Elasticity"]
  end
  subgraph L4["Layer 4 - Performance & Concurrency"]
    CONC_POOL["BoundedWorkerPool & Bulk Coordinator"] --> CONC_MEM["Fixed-Point __int128 Memory"]
  end
  subgraph L5["Layer 5 - Data Layer"]
    DB_PG["PostgreSQL 9-Table Store"]
    DB_RD["Redis SHA-256 Cache"]
  end
  subgraph L6["Layer 6 - Output"]
    OUT_DATA["Price, Yield, Cash Flows & Risk"] --> OUT_VIEW["JSON Response & Dashboard Charts"]
  end

  UI_IN --> API_RT
  API_RT --> CONC_POOL
  CONC_POOL --> CORE_IN
  API_RT <--> DB_RD
  API_RT <--> DB_PG
  CORE_RISK --> OUT_DATA
  OUT_VIEW --> UI_DASH
```
**Request Flow**: Requests enter Drogon, check Redis via SHA-256 key (bond terms, date, snapshot/curve versions, engine version), and on miss run via `BoundedWorkerPool` in C++20. Math uses scaled `__int128` (`Decimal`, $10^{12}$ scale, 256-bit intermediate ops) discounting flows as $P = \sum CF_i \cdot DF(t_i)$ with $DF = (1+y/m)^{-mt}$ or $e^{-yt}$, solving YTM via safeguarded Newton-Raphson + bisection.

## 5. Invariants, Concurrency & Edge Conditions
- **Precision & Invariants**: Monotonic price-vs-yield, `dirty = clean + accrued`, YTM round-trip recovery, linear notional scaling, and bit-identical results across 100 repeated \$1B-notional tiny-yield runs and multi-threaded bulk batches.
- **Edge Handling**: Invalid dates, pre-issue settlement, missing curves, stale snapshots, and non-positive target prices throw explicit errors; saturated queues return HTTP `503` + `Retry-After`.
- **Sanitizers & Tests**: `66` passed, `1` skipped (`LivePostgresAndRedisRoundTripIfConfigured`) out of `67` Release CTest cases. Debug `ASan`+`UBSan` (`ASAN_OPTIONS=detect_container_overflow=0` for Conan `libdrogon.a`) and `TSan` on concurrency/DB tests found zero `yubi::*` issues.

## 6. Empirical Benchmarks & Performance Metrics
**Environment**: Apple Silicon (`arm64`, 8 CPUs), macOS 26.5.1, Apple Clang 21.0.0 (`-O3`), `yubi_server` (`YUBI_REDIS_ENABLED=false`):

| Benchmark / Check | Measured Result |
|---|---|
| `BM_SingleBondFlatRate` / `YieldCurve` | `3,022 ns` (`332.19k/s`) / `7,658 ns` (`130.64k/s`) |
| `BM_BulkMultiThreadPool/10000` | `96.1 ms` wall (`309 ms` single-thread) |
| Live 10,000-Bond HTTP Bulk | `295.46 ms` HTTP (`130.55 ms` engine, `10,000` ok) |
| HTTP Stress `conc=100` (`500` req) | `3,788.2 rps`, `p50=10.52ms`, `p95=21.67ms`, `p99=26.34ms` |
| HTTP Stress `conc=1000` (`1,000` req) | `3,832.2 rps`, `p50=15.78ms`, `p95=32.26ms`, `p99=41.11ms` |
| 50-Digit Python Reference (5 bonds) | Max relative error `2.21e-12` (45-case Boost `< 1e-8`) |

**Incomplete**: Live PG/Redis test was skipped without DB instances; `k6`, Docker Compose, and RSS/CPU under `k6` were not run locally.

## 7. Trade-Off Analysis & Scalability Limits
C++20 with `__int128` removes GC pauses and binary float drift, though `10^-12` quantization can shift tiny `exp(-10.5)` values by ~`1e-13`. Bounded queues protect tail latency via `503` shedding. At 10× load, single-node Drogon, row-wise Postgres `INSERT`s, and single Redis become bottlenecks; scaling needs stateless replicas behind L7 load balancing, Redis Cluster, date-partitioned tables, and `pqxx::stream_to`.

## 8. AI Assistance Audit Log
AI tools helped draft CMake/Conan setup, C++ boilerplate, React views, and tests. **Genuine Bug Caught**: `Decimal::pow_int` failed `ParityAgainstBoostMultiprecisionCppDecFloat50` with `4.4576e-08` error on `$24,464.64` PV because inverting `1.02625` *before* raising to power 10 amplified `10^-12` rounding 10×. Fixed in `src/pricing/decimal.cpp` by computing `1 / base^|exp|` when `|base| >= 1`, dropping error below `1e-11`.
