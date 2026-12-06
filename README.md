# High-Precision Bond Pricing Engine

An institutional fixed-income bond pricing, deterministic cash-flow, risk analytics, and portfolio valuation platform built in **C++20** (Drogon async REST API, `10^12` scaled `__int128` fixed-point `Decimal`, Boost.Multiprecision 50-digit reference verification, PostgreSQL, Redis) and **React + TypeScript + Tailwind CSS + Recharts**.

## Architecture Overview

```mermaid
flowchart LR
    UI["React + TS Dashboard"] --> API["Drogon REST API (C++20)"]
    API --> Pool["BoundedWorkerPool & BulkCoordinator"]
    Pool --> Core["Decimal (10^12) + DayCount + CashFlow + BondPricer + Risk"]
    Core --> Ref["Boost cpp_dec_float_50 Validator"]
    API --> Redis["Redis Look-Aside Cache (SHA-256 keys)"]
    API --> PG["PostgreSQL (9 tables, libpqxx)"]
    API --> Prom["Prometheus /metrics"] --> Graf["Grafana Dashboard"]
```

For full design details and 10x scalability planning, see [docs/ARCHITECTURE.md](file:///Users/haris/Desktop/YUBII/docs/ARCHITECTURE.md), [docs/openapi.yaml](file:///Users/haris/Desktop/YUBII/docs/openapi.yaml), and [docs/AI_AUDIT_LOG.md](file:///Users/haris/Desktop/YUBII/docs/AI_AUDIT_LOG.md).

## Key Implemented Capabilities

- **Authoritative Fixed-Point Decimal (`src/pricing/decimal.*`, `decimal_math.*`)**: Scaled 128-bit integer (`10^12`), 256-bit intermediate multiply/divide, 7 explicit rounding modes, zero `double` constructors, and deterministic fixed-point `exp`/`ln`/`pow`.
- **Day Count & Schedules (`src/day_count/`, `src/cashflow/`)**: `ACT/ACT (ICMA)` (regular & irregular front/back stubs), `ACT/ACT (ISDA)`, `ACT/360`, `ACT/365F`, `30/360` US Bond Basis, leap-year/EOM rules, holiday calendars, and 5 business-day conventions.
- **Valuation, Yield Curve & Risk (`src/market_data/`, `src/pricing/`, `src/risk/`)**: Immutable `MarketDataSnapshot` with staleness rejection, `Linear` & `LogLinearDiscount` interpolation with explicit `Reject`/`Flat` extrapolation, clean/dirty/accrued pricing, bracketed Newton-Raphson + bisection YTM solver, Macaulay/modified duration, convexity, `+1bp` DV01, parallel rate scenarios, and demand elasticity (`HistoricalObserved` vs `Simulated` isolation).
- **Concurrency, Persistence & Cache (`src/concurrency/`, `src/database/`)**: Bounded FIFO worker pool with `QueueFull` `503` backpressure, cooperative `CancellationToken`s, transactional PostgreSQL schema ([001_initial_schema.sql](file:///Users/haris/Desktop/YUBII/scripts/migrations/001_initial_schema.sql)) with 9 tables + sample evaluation fixtures ([002_seed_evaluation_data.sql](file:///Users/haris/Desktop/YUBII/scripts/migrations/002_seed_evaluation_data.sql)), and Redis look-aside caching with circuit-breaker degradation.
- **REST API & Institutional Dashboard (`src/api/`, `frontend/`)**: Drogon HTTP endpoints (`/health`, `/metrics`, `/api/v1/bonds`, `/api/v1/pricing/calculate`, `/api/v1/pricing/bulk`, `/api/v1/pricing/{id}`, `/api/v1/pricing/scenarios`, `/api/v1/analytics/elasticity`, `/api/v1/analytics/performance`, `/api/v1/dashboard`) powering a 7-page React/TypeScript/Recharts UI.

## Quick Start (Local Build & Single-Command Evaluation)

### Prerequisites
- C++20 compiler (Apple Clang / GCC / Clang), CMake >= 3.24, Ninja, Conan 2, Node.js >= 20, Python 3.

### Build & Run Tests
```bash
conan profile detect --force
conan install . --build=missing -s build_type=Release -s compiler.cppstd=20 \
  -c tools.cmake.cmaketoolchain:generator=Ninja
cmake --preset conan-release
cmake --build build/Release -j

# Run unit, live HTTP integration, financial invariant, and edge-case tests
./build/Release/yubi_unit_tests
./build/Release/yubi_integration_tests
./build/Release/yubi_invariant_and_edge_tests
```

### Single-Command End-to-End Evaluation (< 3 minutes)
```bash
chmod +x scripts/run_evaluation.sh
./scripts/run_evaluation.sh
```
This builds/verifies Release C++ binaries, runs all C++ test suites, typechecks and builds the React frontend, starts `yubi_server`, executes single + 10,000-bond live HTTP evaluation requests, and runs Google Benchmark.

### Full Docker Compose Stack (Backend + Frontend + PostgreSQL + Redis + Prometheus + Grafana)
```bash
docker compose up --build -d
```
- **Dashboard UI**: `http://localhost:3000`
- **Backend API**: `http://localhost:8080/health`
- **Prometheus**: `http://localhost:9090`
- **Grafana**: `http://localhost:3001` (`admin` / `yubi_admin`)

### Load Testing (k6)
```bash
k6 run -e YUBI_BASE_URL=http://127.0.0.1:8080 benchmarks/k6_load_test.js
```

## Measured Performance (Apple Silicon, 8 CPUs, Release `-O3`)

From [benchmarks/latest_results.json](file:///Users/haris/Desktop/YUBII/benchmarks/latest_results.json):

| Benchmark | Portfolio Size | Real Time | Throughput |
|---|---:|---:|---:|
| `BM_SingleBondFlatRate` | 1 | 3,011 ns | 332,593 bonds/s |
| `BM_SingleBondYieldCurve` | 1 | 7,598 ns | 131,620 bonds/s |
| `BM_BulkSingleThread` | 10,000 | 305.80 ms | 32,702 bonds/s |
| `BM_BulkMultiThreadPool` | 1,000 | 7.03 ms | ~142,327 bonds/s (wall) |
| `BM_BulkMultiThreadPool` | 10,000 | 84.89 ms | ~117,801 bonds/s (wall) |
| `BM_CacheKeyAndWarmLookup` | 10,000 | 59.16 ms | 169,055 lookups/s |

