# High-Precision Bond Pricing Engine — Engineering Submission

## Candidate & Repository Metadata
- **Candidate Name**: `[TO_BE_FILLED_BY_CANDIDATE]`
- **Institution & Roll Identifier**: `[TO_BE_FILLED_BY_CANDIDATE]`
- **GitHub Repository**: `[TO_BE_FILLED_BY_CANDIDATE]`
- **Target Commit Hash**: `[TO_BE_FILLED_BY_CANDIDATE]`

## 1. Architecture Summary
The platform separates deterministic quantitative finance from I/O, caching, and persistence:
- **Core Financial Libraries (`C++20`)**: `yubi_pricing_core`, `yubi_day_count`, `yubi_cashflow`, `yubi_market_data`, `yubi_pricing_engine`, and `yubi_risk` execute pure fixed-point math (`__int128` scaled by $10^{12}$ with 256-bit intermediate multiply/divide and 7 rounding modes) without binary `double` in authoritative paths or HTTP/DB coupling.
- **Concurrency (`yubi_concurrency`)**: `BoundedWorkerPool` and `BulkPricingCoordinator` bound queue depth, isolate per-item exceptions, support cooperative `CancellationToken` timeouts, and emit immediate `503` + `Retry-After` backpressure on saturation.
- **Persistence & Look-Aside Cache (`yubi_database`)**: `PostgresRepository` uses bounded RAII connection pooling, prepared statements, and transactional migrations across 9 tables (`bonds`, `market_data_snapshots`, `market_data`, `yield_curves`, `pricing_requests`, `pricing_results`, `cash_flows`, `benchmark_runs`, `system_audit_logs`). `RedisPricingCache` uses staleness-safe SHA-256 keys (encoding bond terms, pricing date, snapshot/curve versions, conventions, rounding, engine version) and circuit-breaker degradation.
- **API & Frontend (`yubi_api`, `frontend/`)**: Drogon async HTTP server exposes REST endpoints + `/health` + Prometheus `/metrics`, consumed by a 7-page React + TypeScript + Tailwind + Recharts dashboard.

## 2. Numerical Precision & Reference Verification
`Decimal::pow_int`, `decimal_exp`, `decimal_ln`, and `decimal_pow` perform range reduction in 18-digit `__int128` fixed point. `ReferenceValidator` cross-checks `BondPricer` against 50-digit `Boost.Multiprecision` (`cpp_dec_float_50`) across a 45-case convention/rate grid (`FinancialInvariantTest.Invariant8_Boost50DigitPropertyBasedParityGrid`, `< 1e-8` relative tolerance).

## 3. Verification & Sanitizer Results
- **Release Test Suite**: 64 passed, 1 skipped (`LivePostgresAndRedisRoundTripIfConfigured`, gated on live `YUBI_TEST_PG_DSN`/`YUBI_TEST_REDIS_HOST`) out of 65 CTest cases across unit, live Drogon HTTP integration, financial invariant, and edge-case suites.
- **Sanitizers**: All 3 test binaries (`yubi_unit_tests`, `yubi_integration_tests`, `yubi_invariant_and_edge_tests`) pass under Debug `ASan` + `UBSan` (`ASAN_OPTIONS=detect_container_overflow=0` for uninstrumented Conan `libdrogon.a`), and `ConcurrencyTest` + `DatabaseAndCacheTest` pass cleanly under `ThreadSanitizer`.
- **Frontend**: `tsc --noEmit` and `vite build` pass with zero errors.

## 4. Measured Benchmarks (Apple Silicon, 8 CPUs, Release `-O3`)
Executed via `./build/Release/yubi_benchmarks` (`benchmarks/latest_results.json`):
- Single flat-rate valuation: **3,011 ns** (332,593 bonds/sec)
- Single yield-curve valuation: **7,598 ns** (131,620 bonds/sec)
- 10,000-bond batch (single-threaded): **305.80 ms** (32,702 bonds/sec)
- 10,000-bond batch (`BoundedWorkerPool`): **84.89 ms** wall-clock (~117,801 bonds/sec, 3.60x speedup)
- 10,000 SHA-256 cache-key + warm lookup: **59.16 ms** (169,055 lookups/sec)

## 5. Key Engineering Defects Caught & Resolved
1. **Negative-Exponent Precision Amplification (`Decimal::pow_int`)**: Inverting `1.02625` before raising to power 10 amplified `10^-12` quantization error to `4.46e-08`. Fixed by computing `1 / base^|exp|` when `|base| >= 1`.
2. **Cancellation Hang Risk (`BulkPricingCoordinator`)**: Skipping cancelled/expired tasks in `BoundedWorkerPool` could leave `pending_chunks_` decrements incomplete. Fixed via an `on_cancel` callback invoked on skip or non-draining shutdown.
3. **Conan Dependency Conflict**: Resolving `drogon/1.9.11` (`boost/1.83.0`) against `boost/1.86.0` was solved cleanly by setting `drogon/*:with_boost=False` in `conanfile.py`.

## 6. 10x Scalability Plan
To scale 10x beyond single-node capacity: (1) horizontally shard stateless `yubi_server` instances behind an L7 balancer with Redis Streams for async bulk jobs, (2) partition `pricing_results` and `system_audit_logs` by date and replace row-wise `INSERT`s with `pqxx::stream_to` (`COPY`), and (3) shard Redis cache keys across Redis Cluster nodes.

