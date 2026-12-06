#include <benchmark/benchmark.h>

#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "cashflow/cashflow.hpp"
#include "concurrency/bulk_pricing.hpp"
#include "concurrency/worker_pool.hpp"
#include "database/redis_cache.hpp"
#include "day_count/calendar.hpp"
#include "day_count/date.hpp"
#include "day_count/day_count.hpp"
#include "market_data/market_data.hpp"
#include "pricing/bond_instrument.hpp"
#include "pricing/bond_pricer.hpp"
#include "pricing/decimal.hpp"

namespace {

using yubi::concurrency::BoundedWorkerPool;
using yubi::concurrency::BulkPricingCoordinator;
using yubi::concurrency::BulkPricingItem;
using yubi::concurrency::BulkPricingLimits;
using yubi::concurrency::BulkPricingRequest;
using yubi::concurrency::WorkerPoolConfig;
using yubi::database::PricingCacheKeyInput;
using yubi::database::RedisConfig;
using yubi::database::RedisPricingCache;
using yubi::database::build_pricing_cache_key;
using yubi::day_count::BusinessDayConvention;
using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::DayCountConvention;
using yubi::market_data::ExtrapolationPolicy;
using yubi::market_data::InterpolationMethod;
using yubi::market_data::MarketDataSnapshot;
using yubi::market_data::MarketRateQuote;
using yubi::market_data::YieldCurve;
using yubi::pricing::BondInstrument;
using yubi::pricing::BondPricer;
using yubi::pricing::BondPricingResult;
using yubi::pricing::BondType;
using yubi::pricing::CompoundingConvention;
using yubi::pricing::Decimal;

std::vector<BondInstrument> make_benchmark_portfolio(std::size_t count) {
    std::vector<BondInstrument> out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        BondInstrument b;
        b.id = "BENCH-BOND-" + std::to_string(i);
        b.bond_type = (i % 5 == 0) ? BondType::ZeroCoupon : BondType::FixedRate;
        b.face_value = Decimal::from_int(1000);
        if (b.bond_type == BondType::ZeroCoupon) {
            b.coupon_rate = Decimal::zero();
            b.coupon_frequency = CouponFrequency::Zero;
            b.compounding = CompoundingConvention::Continuous;
            b.day_count = DayCountConvention::Act365F;
        } else {
            const int bp_offset = static_cast<int>(i % 40);
            b.coupon_rate = Decimal::from_string("0.04") +
                            Decimal::from_int(bp_offset).div(Decimal::from_int(10000));
            b.coupon_frequency =
                (i % 2 == 0) ? CouponFrequency::Semiannual : CouponFrequency::Quarterly;
            b.compounding = (i % 2 == 0) ? CompoundingConvention::Semiannual
                                         : CompoundingConvention::Quarterly;
            b.day_count =
                (i % 2 == 0) ? DayCountConvention::ActActICMA : DayCountConvention::Thirty360US;
        }
        b.issue_date = Date::parse_iso("2024-01-15");
        b.maturity_date = Date::from_ymd(2027 + static_cast<int>(i % 8), 1, 15);
        b.business_day_convention = BusinessDayConvention::Unadjusted;
        out.push_back(std::move(b));
    }
    return out;
}

std::shared_ptr<const MarketDataSnapshot> make_benchmark_snapshot() {
    YieldCurve curve(
        "USD_BENCH_CURVE", 1, "USD", CompoundingConvention::Semiannual,
        InterpolationMethod::LogLinearDiscount, ExtrapolationPolicy::Flat,
        {
            {.tenor_years = Decimal::from_string("0.5"), .rate = Decimal::from_string("0.0435")},
            {.tenor_years = Decimal::from_string("2.0"), .rate = Decimal::from_string("0.0455")},
            {.tenor_years = Decimal::from_string("5.0"), .rate = Decimal::from_string("0.0480")},
            {.tenor_years = Decimal::from_string("10.0"), .rate = Decimal::from_string("0.0510")},
            {.tenor_years = Decimal::from_string("30.0"), .rate = Decimal::from_string("0.0535")},
        });
    return std::make_shared<const MarketDataSnapshot>(
        "BENCH-SNAP-1", 1, "BENCHMARK", "2026-01-15T10:00:00Z", int64_t{1768471200},
        int64_t{315360000}, std::map<std::string, MarketRateQuote>{},
        std::map<std::string, YieldCurve>{{"USD_BENCH_CURVE", std::move(curve)}});
}

void BM_SingleBondFlatRate(benchmark::State& state) {
    const auto portfolio = make_benchmark_portfolio(1);
    const auto& bond = portfolio[0];
    const Date pdate = Date::parse_iso("2026-01-15");
    const Decimal rate = Decimal::from_string("0.0475");

    for (auto _ : state) {
        auto res = BondPricer::price_with_rate(bond, pdate, rate);
        benchmark::DoNotOptimize(res);
    }
    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()));
}
BENCHMARK(BM_SingleBondFlatRate);

void BM_SingleBondYieldCurve(benchmark::State& state) {
    const auto portfolio = make_benchmark_portfolio(1);
    const auto& bond = portfolio[0];
    const auto snap = make_benchmark_snapshot();
    const Date pdate = Date::parse_iso("2026-01-15");

    for (auto _ : state) {
        auto res = BondPricer::price_with_snapshot(bond, pdate, snap, "USD_BENCH_CURVE", true);
        benchmark::DoNotOptimize(res);
    }
    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()));
}
BENCHMARK(BM_SingleBondYieldCurve);

void BM_BulkSingleThread(benchmark::State& state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    const auto portfolio = make_benchmark_portfolio(n);
    const Date pdate = Date::parse_iso("2026-01-15");
    const Decimal rate = Decimal::from_string("0.0485");

    for (auto _ : state) {
        Decimal total = Decimal::zero();
        for (const auto& bond : portfolio) {
            total += BondPricer::price_with_rate(bond, pdate, rate).dirty_price;
        }
        benchmark::DoNotOptimize(total);
    }
    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(n));
}
BENCHMARK(BM_BulkSingleThread)
    ->Arg(1)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Unit(benchmark::kMillisecond);

void BM_BulkMultiThreadPool(benchmark::State& state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    const auto portfolio = make_benchmark_portfolio(n);
    const Date pdate = Date::parse_iso("2026-01-15");
    const Decimal rate = Decimal::from_string("0.0485");

    const std::size_t workers = std::max<std::size_t>(4, std::thread::hardware_concurrency());
    BoundedWorkerPool pool(WorkerPoolConfig{.worker_count = workers, .max_queue_depth = 4096});
    BulkPricingCoordinator coord(
        pool, BulkPricingLimits{.max_items_per_request = 20000, .batch_size = 32});

    uint64_t seq = 0;
    for (auto _ : state) {
        BulkPricingRequest req;
        req.job_id = "bench-" + std::to_string(++seq);
        req.items.reserve(n);
        for (const auto& bond : portfolio) {
            req.items.push_back(
                BulkPricingItem{.bond = bond, .pricing_date = pdate, .override_discount_rate = rate});
        }
        auto res = coord.price_bulk_sync(std::move(req));
        benchmark::DoNotOptimize(res);
    }
    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(n));
}
BENCHMARK(BM_BulkMultiThreadPool)
    ->Arg(1)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Unit(benchmark::kMillisecond);

void BM_CacheKeyAndWarmLookup(benchmark::State& state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    const auto portfolio = make_benchmark_portfolio(n);
    const Date pdate = Date::parse_iso("2026-01-15");
    const Decimal rate = Decimal::from_string("0.0485");

    std::unordered_map<std::string, BondPricingResult> warm_cache;
    std::vector<PricingCacheKeyInput> inputs;
    warm_cache.reserve(n);
    inputs.reserve(n);
    for (const auto& bond : portfolio) {
        const auto res = BondPricer::price_with_rate(bond, pdate, rate);
        PricingCacheKeyInput ki;
        ki.bond_id = bond.id;
        ki.canonical_bond_terms = bond.canonical_terms_string();
        ki.pricing_date = pdate;
        ki.snapshot_id = "DIRECT_RATE";
        ki.snapshot_version = 1;
        ki.rate_or_curve_id = rate.to_string();
        ki.conventions = res.conventions_summary;
        const std::string key = build_pricing_cache_key(ki);
        warm_cache.emplace(key, res);
        inputs.push_back(std::move(ki));
    }

    for (auto _ : state) {
        Decimal sum = Decimal::zero();
        for (const auto& ki : inputs) {
            const std::string k = build_pricing_cache_key(ki);
            sum += warm_cache.at(k).dirty_price;
        }
        benchmark::DoNotOptimize(sum);
    }
    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(n));
}
BENCHMARK(BM_CacheKeyAndWarmLookup)
    ->Arg(1)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Unit(benchmark::kMillisecond);

}  // namespace

BENCHMARK_MAIN();

