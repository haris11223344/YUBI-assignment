#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "concurrency/worker_pool.hpp"
#include "day_count/calendar.hpp"
#include "day_count/date.hpp"
#include "market_data/market_data.hpp"
#include "pricing/bond_instrument.hpp"
#include "pricing/bond_pricer.hpp"
#include "pricing/decimal.hpp"

namespace yubi::concurrency {

enum class BulkJobStatus {
    Queued,
    Running,
    Completed,
    PartiallyCompleted,
    TimedOut,
    Failed
};

class ResourceLimitExceededError : public std::invalid_argument {
public:
    using std::invalid_argument::invalid_argument;
};

struct BulkPricingItem {
    yubi::pricing::BondInstrument bond;
    yubi::day_count::Date pricing_date{yubi::day_count::Date::from_ymd(2024, 1, 1)};
    std::optional<yubi::pricing::Decimal> override_discount_rate{};
    std::string rate_or_curve_id;
    bool use_curve{false};
};

struct BulkItemError {
    std::size_t index{0};
    std::string bond_id;
    std::string error_code;
    std::string message;
};

struct BulkJobResult {
    std::string job_id;
    std::string idempotency_key;
    BulkJobStatus status{BulkJobStatus::Queued};
    std::size_t total_items{0};
    std::size_t succeeded_count{0};
    std::size_t failed_count{0};
    std::vector<yubi::pricing::BondPricingResult> succeeded;
    std::vector<BulkItemError> failed;
    uint64_t elapsed_micros{0};
};

struct BulkPricingLimits {
    std::size_t max_items_per_request{10000};
    std::size_t batch_size{16};
    std::chrono::milliseconds default_timeout{std::chrono::seconds(30)};
    std::size_t max_retained_jobs{4096};
};

struct BulkPricingRequest {
    std::string job_id;
    std::string idempotency_key;
    std::shared_ptr<const yubi::market_data::MarketDataSnapshot> snapshot;
    std::vector<BulkPricingItem> items;
    std::optional<int64_t> evaluation_epoch_seconds{};
    yubi::day_count::HolidayCalendar calendar{
        yubi::day_count::HolidayCalendar::weekends_only()};
    std::optional<std::chrono::milliseconds> timeout{};
    yubi::pricing::RoundingMode rounding{yubi::pricing::RoundingMode::HalfEven};
};

/// Thread-safe handle to an asynchronous or in-flight bulk pricing job.
class BulkJobHandle {
public:
    BulkJobHandle(std::string job_id,
                  std::string idempotency_key,
                  std::size_t total_items,
                  std::shared_ptr<CancellationToken> token);

    [[nodiscard]] const std::string& job_id() const noexcept { return job_id_; }
    [[nodiscard]] const std::string& idempotency_key() const noexcept { return idempotency_key_; }

    [[nodiscard]] bool is_done() const noexcept;
    void cancel() noexcept;

    /// Blocks until completion; if timeout elapses first, cancels remaining work and returns current snapshot.
    [[nodiscard]] BulkJobResult wait();
    [[nodiscard]] BulkJobResult wait_for(std::chrono::milliseconds timeout);

    /// Non-blocking snapshot of current job state/result.
    [[nodiscard]] BulkJobResult snapshot() const;

    /// Registers a completion callback invoked exactly once when all chunks finish (or immediately if already done).
    void on_complete(std::function<void(const BulkJobResult&)> cb);

private:
    friend class BulkPricingCoordinator;

    struct ItemSlot {
        bool ok{false};
        std::optional<yubi::pricing::BondPricingResult> result;
        std::optional<BulkItemError> error;
    };

    void mark_running();
    void record_item(std::size_t idx, ItemSlot slot);
    void complete_chunk(bool timed_out_or_cancelled);
    void force_fail(const std::string& error_code, const std::string& message);

    std::string job_id_;
    std::string idempotency_key_;
    std::size_t total_items_;
    std::shared_ptr<CancellationToken> token_;
    std::chrono::steady_clock::time_point start_time_;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    BulkJobStatus status_{BulkJobStatus::Queued};
    std::size_t pending_chunks_{0};
    bool had_timeout_or_cancel_{false};
    std::vector<ItemSlot> slots_;
    std::vector<std::function<void(const BulkJobResult&)>> callbacks_;
    std::optional<BulkJobResult> finalized_result_;
};

/// Coordinates bounded parallel bulk pricing across a BoundedWorkerPool with
/// per-request resource limits, backpressure rejection, and in-process idempotency.
class BulkPricingCoordinator {
public:
    BulkPricingCoordinator(BoundedWorkerPool& pool, BulkPricingLimits limits = {});

    /// Submits a bulk pricing job to the bounded pool.
    /// Throws ResourceLimitExceededError if request violates limits.
    /// Throws PoolRejectedError if the worker pool queue saturates.
    [[nodiscard]] std::shared_ptr<BulkJobHandle> submit(BulkPricingRequest request);

    /// Submits and waits up to the effective request timeout.
    [[nodiscard]] BulkJobResult price_bulk_sync(BulkPricingRequest request);

    /// Looks up a previously submitted job by job_id (returns nullptr if unknown/evicted).
    [[nodiscard]] std::shared_ptr<BulkJobHandle> find_job(const std::string& job_id) const;

    [[nodiscard]] const BulkPricingLimits& limits() const noexcept { return limits_; }

private:
    BoundedWorkerPool& pool_;
    BulkPricingLimits limits_;

    mutable std::mutex registry_mutex_;
    std::unordered_map<std::string, std::shared_ptr<BulkJobHandle>> jobs_by_id_;
    std::unordered_map<std::string, std::shared_ptr<BulkJobHandle>> jobs_by_idempotency_;
    std::deque<std::string> insertion_order_;
    std::atomic<uint64_t> seq_{0};
};

}  // namespace yubi::concurrency
