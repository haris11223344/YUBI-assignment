#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "api/metrics_registry.hpp"
#include "concurrency/bulk_pricing.hpp"
#include "concurrency/worker_pool.hpp"
#include "database/pg_repository.hpp"
#include "database/redis_cache.hpp"
#include "market_data/market_data.hpp"
#include "pricing/bond_instrument.hpp"
#include "pricing/bond_pricer.hpp"

namespace yubi::api {

struct AppServiceConfig {
    std::string pg_dsn{};
    std::string migrations_dir{"scripts/migrations"};
    yubi::database::RedisConfig redis{};
    yubi::concurrency::WorkerPoolConfig worker_pool{.worker_count = 4, .max_queue_depth = 512};
    yubi::concurrency::BulkPricingLimits bulk_limits{};
    std::size_t max_body_bytes{8U * 1024U * 1024U};
    bool seed_evaluation_data_in_memory{true};
};

/// Central application coordinator orchestrating domain engines, concurrency pool,
/// Redis look-aside cache, PostgreSQL repository (or standalone in-memory ledger),
/// and Prometheus telemetry.
class AppService {
public:
    explicit AppService(AppServiceConfig config = {});
    ~AppService();

    AppService(const AppService&) = delete;
    AppService& operator=(const AppService&) = delete;

    [[nodiscard]] std::size_t max_body_bytes() const noexcept { return config_.max_body_bytes; }
    [[nodiscard]] MetricsRegistry& metrics() noexcept { return metrics_; }
    [[nodiscard]] const MetricsRegistry& metrics() const noexcept { return metrics_; }

    [[nodiscard]] nlohmann::json health_status();
    [[nodiscard]] std::string prometheus_metrics();

    [[nodiscard]] nlohmann::json create_bond(const nlohmann::json& body);
    [[nodiscard]] nlohmann::json list_bonds(std::size_t limit = 100);
    [[nodiscard]] nlohmann::json get_bond(const std::string& bond_id);
    [[nodiscard]] nlohmann::json get_bond_cashflows(const std::string& bond_id);

    [[nodiscard]] nlohmann::json list_snapshots();
    [[nodiscard]] nlohmann::json create_snapshot(const nlohmann::json& body);

    [[nodiscard]] nlohmann::json calculate_pricing(const nlohmann::json& body,
                                                   const std::string& request_id);
    [[nodiscard]] std::pair<int, nlohmann::json> calculate_bulk_pricing(
        const nlohmann::json& body,
        const std::string& request_id);
    [[nodiscard]] nlohmann::json get_pricing_by_id(const std::string& id);

    [[nodiscard]] nlohmann::json compute_scenarios(const nlohmann::json& body);
    [[nodiscard]] nlohmann::json estimate_elasticity(const nlohmann::json& body);
    [[nodiscard]] nlohmann::json get_performance_analytics();
    [[nodiscard]] nlohmann::json get_dashboard_summary();

    void record_benchmark_run(const yubi::database::BenchmarkRunRecord& run);

private:
    struct StandaloneSingleRecord {
        std::string request_id;
        std::string idempotency_key;
        bool cache_hit{false};
        yubi::pricing::BondPricingResult result;
    };

    void seed_evaluation_fixtures();
    void refresh_telemetry();
    [[nodiscard]] yubi::pricing::BondInstrument resolve_bond_from_request(
        const nlohmann::json& body,
        bool persist_inline_if_pg);
    [[nodiscard]] std::shared_ptr<const yubi::market_data::MarketDataSnapshot> resolve_snapshot(
        const std::string& snapshot_id);
    [[nodiscard]] std::string next_id(const char* prefix);

    AppServiceConfig config_;
    MetricsRegistry metrics_;
    yubi::concurrency::BoundedWorkerPool worker_pool_;
    yubi::concurrency::BulkPricingCoordinator bulk_coordinator_;
    yubi::database::RedisPricingCache redis_cache_;
    std::unique_ptr<yubi::database::PostgresRepository> pg_repo_;

    std::atomic<uint64_t> id_seq_{0};

    mutable std::mutex state_mutex_;
    std::map<std::string, yubi::pricing::BondInstrument> mem_bonds_;
    std::map<std::string, std::shared_ptr<const yubi::market_data::MarketDataSnapshot>>
        mem_snapshots_;
    std::unordered_map<std::string, StandaloneSingleRecord> mem_single_by_req_;
    std::unordered_map<std::string, std::string> mem_single_req_by_idem_;
    std::vector<std::string> mem_recent_request_ids_;
    std::vector<yubi::database::BenchmarkRunRecord> mem_benchmarks_;
};

}  // namespace yubi::api

