#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#include "concurrency/bulk_pricing.hpp"
#include "concurrency/worker_pool.hpp"

namespace {

using yubi::concurrency::BoundedWorkerPool;
using yubi::concurrency::BulkJobHandle;
using yubi::concurrency::BulkJobResult;
using yubi::concurrency::BulkJobStatus;
using yubi::concurrency::BulkPricingCoordinator;
using yubi::concurrency::BulkPricingItem;
using yubi::concurrency::BulkPricingLimits;
using yubi::concurrency::BulkPricingRequest;
using yubi::concurrency::CancellationToken;
using yubi::concurrency::PoolRejectedError;
using yubi::concurrency::ResourceLimitExceededError;
using yubi::concurrency::SubmitStatus;
using yubi::concurrency::WorkerPoolConfig;
using yubi::concurrency::WorkerPoolStats;
using yubi::day_count::BusinessDayConvention;
using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::DayCountConvention;
using yubi::market_data::MarketDataSnapshot;
using yubi::market_data::MarketRateQuote;
using yubi::market_data::YieldCurve;
using yubi::pricing::BondInstrument;
using yubi::pricing::BondPricer;
using yubi::pricing::BondType;
using yubi::pricing::CompoundingConvention;
using yubi::pricing::Decimal;

BondInstrument make_bond(const std::string& id) {
    BondInstrument bond;
    bond.id = id;
    bond.bond_type = BondType::FixedRate;
    bond.face_value = Decimal::from_int(1000);
    bond.coupon_rate = Decimal::from_string("0.05");
    bond.issue_date = Date::parse_iso("2024-01-15");
    bond.maturity_date = Date::parse_iso("2029-01-15");
    bond.coupon_frequency = CouponFrequency::Semiannual;
    bond.day_count = DayCountConvention::ActActICMA;
    bond.business_day_convention = BusinessDayConvention::Unadjusted;
    bond.compounding = CompoundingConvention::Semiannual;
    return bond;
}

std::shared_ptr<const MarketDataSnapshot> make_snapshot() {
    return std::make_shared<const MarketDataSnapshot>(
        "SNAP-CONC-1",
        1,
        "TEST_FEED",
        "2024-04-15T10:00:00Z",
        1713175200,
        3600,
        std::map<std::string, MarketRateQuote>{
            {"USD_5Y", MarketRateQuote{"USD_5Y", Decimal::from_string("0.055"), "TEST_FEED",
                                       "2024-04-15T10:00:00Z"}},
        },
        std::map<std::string, YieldCurve>{});
}

TEST(ConcurrencyTest, QueueFullBackpressureAndExceptionIsolation) {
    BoundedWorkerPool pool(WorkerPoolConfig{.worker_count = 1, .max_queue_depth = 2});

    std::mutex gate_mu;
    std::condition_variable gate_cv;
    bool gate_open = false;
    bool first_started = false;

    // Task 0 blocks the sole worker so queued items accumulate.
    ASSERT_EQ(pool.try_submit([&]() {
        {
            std::lock_guard<std::mutex> lk(gate_mu);
            first_started = true;
        }
        gate_cv.notify_all();
        std::unique_lock<std::mutex> lk(gate_mu);
        gate_cv.wait(lk, [&]() { return gate_open; });
    }),
              SubmitStatus::Accepted);

    {
        std::unique_lock<std::mutex> lk(gate_mu);
        gate_cv.wait(lk, [&]() { return first_started; });
    }

    // Fill queue to capacity (depth = 2): 1 raw throwing task + 1 future returning 42
    ASSERT_EQ(pool.try_submit([]() { throw std::runtime_error("isolated raw failure"); }),
              SubmitStatus::Accepted);
    auto [st2, fut2] = pool.try_submit_future([]() -> int { return 42; });
    EXPECT_EQ(st2, SubmitStatus::Accepted);

    // Next submission must be rejected immediately without blocking
    EXPECT_EQ(pool.try_submit([]() {}), SubmitStatus::QueueFull);

    {
        std::lock_guard<std::mutex> lk(gate_mu);
        gate_open = true;
    }
    gate_cv.notify_all();

    EXPECT_EQ(fut2.get(), 42);

    // Also verify try_submit_future propagates exceptions to the caller cleanly
    auto [st3, fut3] = pool.try_submit_future([]() -> int {
        throw std::runtime_error("isolated future failure");
    });
    ASSERT_EQ(st3, SubmitStatus::Accepted);
    EXPECT_THROW((void)fut3.get(), std::runtime_error);

    pool.shutdown(true);
    const WorkerPoolStats stats = pool.stats();
    EXPECT_EQ(stats.submitted_count, 4U);
    EXPECT_EQ(stats.rejected_queue_full_count, 1U);
    EXPECT_EQ(stats.completed_count, 3U);
    EXPECT_EQ(stats.failed_count, 1U);
    EXPECT_EQ(pool.try_submit([]() {}), SubmitStatus::ShuttingDown);
}

TEST(ConcurrencyTest, CooperativeCancellationAndGracefulShutdown) {
    BoundedWorkerPool pool(WorkerPoolConfig{.worker_count = 1, .max_queue_depth = 8});

    std::atomic<bool> hold{true};
    std::atomic<bool> worker_busy{false};
    ASSERT_EQ(pool.try_submit([&]() {
        worker_busy.store(true);
        while (hold.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }),
              SubmitStatus::Accepted);
    while (!worker_busy.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    auto token = std::make_shared<CancellationToken>();
    std::atomic<bool> task_ran{false};
    std::atomic<bool> on_cancel_ran{false};
    ASSERT_EQ(pool.try_submit(
                  [&]() { task_ran.store(true); },
                  token,
                  [&]() { on_cancel_ran.store(true); }),
              SubmitStatus::Accepted);

    token->cancel();
    hold.store(false);
    pool.shutdown(true);

    EXPECT_FALSE(task_ran.load());
    EXPECT_TRUE(on_cancel_ran.load());
    EXPECT_EQ(pool.stats().timed_out_or_cancelled_count, 1U);
}

TEST(ConcurrencyTest, BulkCoordinatorIsolatesErrorsAndSupportsIdempotency) {
    BoundedWorkerPool pool(WorkerPoolConfig{.worker_count = 4, .max_queue_depth = 64});
    BulkPricingCoordinator coordinator(
        pool,
        BulkPricingLimits{
            .max_items_per_request = 500,
            .batch_size = 4,
            .default_timeout = std::chrono::seconds(5),
        });

    auto snap = make_snapshot();
    const Date pricing_date = Date::parse_iso("2024-04-15");

    std::vector<BulkPricingItem> items;
    for (int i = 0; i < 10; ++i) {
        items.push_back(BulkPricingItem{
            .bond = make_bond("BOND-" + std::to_string(i)),
            .pricing_date = pricing_date,
            .rate_or_curve_id = "USD_5Y",
            .use_curve = false,
        });
    }
    // Inject one invalid bond and one missing rate
    items[3].bond.face_value = Decimal::zero();
    items[7].rate_or_curve_id = "MISSING_KEY";

    BulkPricingRequest req1;
    req1.idempotency_key = "idem-batch-001";
    req1.snapshot = snap;
    req1.items = items;
    req1.evaluation_epoch_seconds = 1713175500;

    BulkPricingRequest req2 = req1;
    req2.job_id = "should-not-create-duplicate";

    auto h1 = coordinator.submit(req1);
    auto h2 = coordinator.submit(req2);
    EXPECT_EQ(h1->job_id(), h2->job_id());

    std::atomic<bool> cb_called{false};
    h1->on_complete([&](const BulkJobResult& r) {
        cb_called.store(r.status == BulkJobStatus::PartiallyCompleted);
    });

    const BulkJobResult res = h1->wait();
    EXPECT_EQ(res.status, BulkJobStatus::PartiallyCompleted);
    EXPECT_EQ(res.total_items, 10U);
    EXPECT_EQ(res.succeeded_count, 8U);
    EXPECT_EQ(res.failed_count, 2U);
    EXPECT_TRUE(cb_called.load());

    const auto expected_single =
        BondPricer::price_with_snapshot(make_bond("BOND-0"), pricing_date, snap, "USD_5Y", false);
    for (const auto& ok_item : res.succeeded) {
        EXPECT_EQ(ok_item.dirty_price, expected_single.dirty_price);
        EXPECT_EQ(ok_item.clean_price, expected_single.clean_price);
    }

    // Resource limit enforcement
    BulkPricingRequest too_big;
    too_big.snapshot = snap;
    too_big.items.assign(501, items[0]);
    EXPECT_THROW((void)coordinator.submit(std::move(too_big)), ResourceLimitExceededError);
}

TEST(ConcurrencyTest, MultiThreadedConcurrentRequestsMatchDeterministicBaseline) {
    BoundedWorkerPool pool(WorkerPoolConfig{.worker_count = 4, .max_queue_depth = 256});
    BulkPricingCoordinator coordinator(
        pool,
        BulkPricingLimits{
            .max_items_per_request = 1000,
            .batch_size = 8,
            .default_timeout = std::chrono::seconds(10),
        });

    auto snap = make_snapshot();
    const Date pricing_date = Date::parse_iso("2024-04-15");
    const auto baseline =
        BondPricer::price_with_snapshot(make_bond("REF"), pricing_date, snap, "USD_5Y", false);

    constexpr int kThreads = 6;
    constexpr int kJobsPerThread = 4;
    constexpr int kItemsPerJob = 24;

    std::atomic<int> failures{0};
    std::vector<std::thread> clients;
    for (int t = 0; t < kThreads; ++t) {
        clients.emplace_back([&, t]() {
            for (int j = 0; j < kJobsPerThread; ++j) {
                BulkPricingRequest req;
                req.idempotency_key = "thr-" + std::to_string(t) + "-job-" + std::to_string(j);
                req.snapshot = snap;
                req.evaluation_epoch_seconds = 1713175500;
                for (int k = 0; k < kItemsPerJob; ++k) {
                    req.items.push_back(BulkPricingItem{
                        .bond = make_bond("B-" + std::to_string(k)),
                        .pricing_date = pricing_date,
                        .rate_or_curve_id = "USD_5Y",
                        .use_curve = false,
                    });
                }
                const BulkJobResult res = coordinator.price_bulk_sync(std::move(req));
                if (res.status != BulkJobStatus::Completed ||
                    res.succeeded_count != kItemsPerJob) {
                    failures.fetch_add(1);
                    continue;
                }
                for (const auto& item : res.succeeded) {
                    if (item.dirty_price != baseline.dirty_price ||
                        item.clean_price != baseline.clean_price) {
                        failures.fetch_add(1);
                    }
                }
            }
        });
    }
    for (auto& c : clients) {
        c.join();
    }
    EXPECT_EQ(failures.load(), 0);
}

}  // namespace

