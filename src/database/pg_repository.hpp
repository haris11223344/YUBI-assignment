#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "cashflow/cashflow.hpp"
#include "concurrency/bulk_pricing.hpp"
#include "day_count/date.hpp"
#include "market_data/market_data.hpp"
#include "pricing/bond_instrument.hpp"
#include "pricing/bond_pricer.hpp"

namespace pqxx {
class connection;
}

namespace yubi::database {

class DatabaseError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class DatabaseUnavailableError : public DatabaseError {
public:
    using DatabaseError::DatabaseError;
};

class DatabaseQueryError : public DatabaseError {
public:
    using DatabaseError::DatabaseError;
};

struct PostgresConfig {
    std::string connection_string;
    std::size_t min_connections{1};
    std::size_t max_connections{16};
    int acquire_timeout_ms{2000};
};

struct PersistedPricingRecord {
    std::string request_id;
    std::string idempotency_key;
    std::string request_type;
    std::string status;
    std::string pricing_date;
    int total_items{0};
    int succeeded_items{0};
    int failed_items{0};
    std::vector<yubi::pricing::BondPricingResult> results;
    std::string payload_json;
};

struct BenchmarkRunRecord {
    std::string run_id;
    std::string suite_name;
    std::string mode;
    int dataset_size{0};
    int concurrency_level{1};
    double throughput_rps{0.0};
    double avg_latency_ms{0.0};
    double p50_latency_ms{0.0};
    double p95_latency_ms{0.0};
    double p99_latency_ms{0.0};
    double error_rate{0.0};
    double cache_hit_ratio{0.0};
    std::string metadata_json{"{}"};
    std::string recorded_at;
};

struct DashboardStatsRecord {
    uint64_t total_bonds{0};
    uint64_t total_pricing_requests{0};
    uint64_t succeeded_pricing_items{0};
    uint64_t failed_pricing_items{0};
};

class PgConnectionPool;

/// RAII lease returning a PostgreSQL connection to PgConnectionPool on destruction.
class PgConnectionLease {
public:
    PgConnectionLease(PgConnectionPool& pool, std::unique_ptr<pqxx::connection> conn);
    ~PgConnectionLease();

    PgConnectionLease(const PgConnectionLease&) = delete;
    PgConnectionLease& operator=(const PgConnectionLease&) = delete;
    PgConnectionLease(PgConnectionLease&& other) noexcept;
    PgConnectionLease& operator=(PgConnectionLease&&) = delete;

    [[nodiscard]] pqxx::connection& conn();

private:
    PgConnectionPool* pool_;
    std::unique_ptr<pqxx::connection> conn_;
};

/// Bounded, thread-safe PostgreSQL connection pool with prepared-statement setup.
class PgConnectionPool {
public:
    explicit PgConnectionPool(PostgresConfig config);
    ~PgConnectionPool();

    PgConnectionPool(const PgConnectionPool&) = delete;
    PgConnectionPool& operator=(const PgConnectionPool&) = delete;

    [[nodiscard]] PgConnectionLease acquire();
    [[nodiscard]] bool ping();

private:
    friend class PgConnectionLease;

    std::unique_ptr<pqxx::connection> open_connection();
    void release(std::unique_ptr<pqxx::connection> conn);

    PostgresConfig config_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::unique_ptr<pqxx::connection>> idle_;
    std::size_t total_checked_out_{0};
};

/// Authoritative PostgreSQL persistence repository using transactions and prepared statements.
class PostgresRepository {
public:
    explicit PostgresRepository(PostgresConfig config);

    [[nodiscard]] bool ping();
    void apply_migrations(const std::string& migrations_dir);

    void save_bond_with_schedule(const yubi::pricing::BondInstrument& bond,
                                 const std::vector<yubi::cashflow::CashFlowPeriod>& schedule);
    [[nodiscard]] std::optional<yubi::pricing::BondInstrument> get_bond(
        const std::string& bond_id);
    [[nodiscard]] std::vector<yubi::pricing::BondInstrument> list_bonds(std::size_t limit = 100);
    [[nodiscard]] std::vector<yubi::cashflow::CashFlowPeriod> get_bond_cashflows(
        const std::string& bond_id);

    void save_market_snapshot(const yubi::market_data::MarketDataSnapshot& snapshot);
    [[nodiscard]] std::shared_ptr<const yubi::market_data::MarketDataSnapshot>
    get_market_snapshot(const std::string& snapshot_id);

    void save_single_pricing(const std::string& request_id,
                             const std::string& idempotency_key,
                             const yubi::pricing::BondPricingResult& result,
                             const std::string& payload_json);

    void save_bulk_pricing(const yubi::concurrency::BulkJobResult& bulk_result,
                           const std::string& snapshot_id,
                           const yubi::day_count::Date& pricing_date,
                           const std::string& payload_json);

    [[nodiscard]] std::optional<PersistedPricingRecord> get_pricing_by_request_id(
        const std::string& request_id);
    [[nodiscard]] std::optional<PersistedPricingRecord> get_pricing_by_idempotency_key(
        const std::string& idempotency_key);
    [[nodiscard]] std::vector<PersistedPricingRecord> list_recent_pricing(
        std::size_t limit = 25);

    void save_benchmark_run(const BenchmarkRunRecord& run);
    [[nodiscard]] std::vector<BenchmarkRunRecord> list_benchmark_runs(std::size_t limit = 50);

    void record_audit_log(const std::optional<std::string>& request_id,
                          const std::string& event_type,
                          const std::string& severity,
                          const std::string& message,
                          const std::string& details_json = "{}");

    [[nodiscard]] DashboardStatsRecord get_dashboard_stats();

private:
    PgConnectionPool pool_;
};

}  // namespace yubi::database

