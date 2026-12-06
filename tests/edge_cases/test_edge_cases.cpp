#include <gtest/gtest.h>

#include <memory>

#include "cashflow/cashflow.hpp"
#include "database/pg_repository.hpp"
#include "database/redis_cache.hpp"
#include "day_count/calendar.hpp"
#include "day_count/date.hpp"
#include "day_count/day_count.hpp"
#include "market_data/market_data.hpp"
#include "pricing/bond_instrument.hpp"
#include "pricing/bond_pricer.hpp"
#include "pricing/decimal.hpp"

namespace {

using yubi::cashflow::CashFlowGenerator;
using yubi::database::DatabaseUnavailableError;
using yubi::database::PostgresConfig;
using yubi::database::PostgresRepository;
using yubi::database::RedisConfig;
using yubi::database::RedisPricingCache;
using yubi::day_count::BusinessDayConvention;
using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::DayCountConvention;
using yubi::day_count::HolidayCalendar;
using yubi::day_count::InvalidDateError;
using yubi::market_data::ExtrapolationPolicy;
using yubi::market_data::InterpolationMethod;
using yubi::market_data::MarketDataSnapshot;
using yubi::market_data::MarketRateQuote;
using yubi::market_data::MissingMarketDataError;
using yubi::market_data::StaleMarketDataError;
using yubi::market_data::YieldCurve;
using yubi::pricing::BondInstrument;
using yubi::pricing::BondPricer;
using yubi::pricing::BondType;
using yubi::pricing::CompoundingConvention;
using yubi::pricing::Decimal;
using yubi::pricing::InvalidBondTermSheetError;
using yubi::pricing::PricingError;
using yubi::pricing::StubConvention;

TEST(EdgeCaseTest, LeapYearFeb29AndEndOfMonthPreservation) {
    BondInstrument bond;
    bond.id = "EDGE-LEAP-29";
    bond.bond_type = BondType::FixedRate;
    bond.face_value = Decimal::from_int(1000);
    bond.coupon_rate = Decimal::from_string("0.045");
    bond.issue_date = Date::parse_iso("2024-02-29");
    bond.maturity_date = Date::parse_iso("2028-02-29");
    bond.coupon_frequency = CouponFrequency::Semiannual;
    bond.day_count = DayCountConvention::ActActISDA;
    bond.business_day_convention = BusinessDayConvention::Unadjusted;
    bond.compounding = CompoundingConvention::Semiannual;
    bond.end_of_month = true;

    const auto sched = CashFlowGenerator::generate(bond);
    ASSERT_EQ(sched.size(), 8U);
    EXPECT_EQ(sched[0].accrual_end, Date::parse_iso("2024-08-31"));
    EXPECT_EQ(sched[1].accrual_end, Date::parse_iso("2025-02-28"));
    EXPECT_EQ(sched[7].accrual_end, Date::parse_iso("2028-02-29"));

    const auto res =
        BondPricer::price_with_rate(bond, Date::parse_iso("2024-02-29"), Decimal::from_string("0.045"));
    EXPECT_GT(res.dirty_price, Decimal::from_int(900));
    EXPECT_EQ(res.accrued_interest, Decimal::zero());
}

TEST(EdgeCaseTest, OneDayAndFiftyYearMaturityBounds) {
    BondInstrument one_day;
    one_day.id = "EDGE-1D";
    one_day.bond_type = BondType::ZeroCoupon;
    one_day.face_value = Decimal::from_int(1000);
    one_day.coupon_rate = Decimal::zero();
    one_day.issue_date = Date::parse_iso("2024-02-28");
    one_day.maturity_date = Date::parse_iso("2024-02-29");
    one_day.coupon_frequency = CouponFrequency::Zero;
    one_day.day_count = DayCountConvention::Act365F;
    one_day.business_day_convention = BusinessDayConvention::Unadjusted;
    one_day.compounding = CompoundingConvention::Continuous;

    const auto r1 = BondPricer::price_with_rate(one_day, Date::parse_iso("2024-02-28"),
                                                Decimal::from_string("0.05"));
    EXPECT_GT(r1.dirty_price, Decimal::from_int(999));
    EXPECT_LT(r1.dirty_price, Decimal::from_int(1000));

    BondInstrument fifty_year;
    fifty_year.id = "EDGE-50Y";
    fifty_year.bond_type = BondType::FixedRate;
    fifty_year.face_value = Decimal::from_int(1000);
    fifty_year.coupon_rate = Decimal::from_string("0.05");
    fifty_year.issue_date = Date::parse_iso("2024-01-15");
    fifty_year.maturity_date = Date::parse_iso("2074-01-15");
    fifty_year.coupon_frequency = CouponFrequency::Semiannual;
    fifty_year.day_count = DayCountConvention::Thirty360US;
    fifty_year.business_day_convention = BusinessDayConvention::Unadjusted;
    fifty_year.compounding = CompoundingConvention::Semiannual;

    const auto sched50 = CashFlowGenerator::generate(fifty_year);
    ASSERT_EQ(sched50.size(), 100U);
    const auto r50 = BondPricer::price_with_rate(fifty_year, Date::parse_iso("2024-01-15"),
                                                 Decimal::from_string("0.05"));
    EXPECT_LE((r50.clean_price - Decimal::from_int(1000)).abs(),
              Decimal::from_string("0.0001"));
}

TEST(EdgeCaseTest, IrregularLongAndShortStubSchedules) {
    for (const auto stub : {StubConvention::ShortFront, StubConvention::LongFront,
                            StubConvention::ShortBack, StubConvention::LongBack}) {
        BondInstrument b;
        b.id = "EDGE-STUB";
        b.bond_type = BondType::FixedRate;
        b.face_value = Decimal::from_int(1000);
        b.coupon_rate = Decimal::from_string("0.06");
        b.issue_date = Date::parse_iso("2024-02-10");
        b.maturity_date = Date::parse_iso("2026-06-15");
        b.coupon_frequency = CouponFrequency::Semiannual;
        b.day_count = DayCountConvention::ActActICMA;
        b.business_day_convention = BusinessDayConvention::Unadjusted;
        b.compounding = CompoundingConvention::Semiannual;
        b.stub_convention = stub;

        const auto cf = CashFlowGenerator::generate(b);
        ASSERT_FALSE(cf.empty());
        const auto res = BondPricer::price_with_rate(b, Date::parse_iso("2024-05-01"),
                                                     Decimal::from_string("0.055"));
        EXPECT_GT(res.dirty_price, Decimal::from_int(950));
    }
}

TEST(EdgeCaseTest, NegativeAndExtremeRatesAndMissingCurveExtrapolation) {
    BondInstrument b;
    b.id = "EDGE-NEG-RATE";
    b.bond_type = BondType::FixedRate;
    b.face_value = Decimal::from_int(1000);
    b.coupon_rate = Decimal::from_string("0.04");
    b.issue_date = Date::parse_iso("2024-01-15");
    b.maturity_date = Date::parse_iso("2027-01-15");
    b.coupon_frequency = CouponFrequency::Annual;
    b.day_count = DayCountConvention::Act365F;
    b.business_day_convention = BusinessDayConvention::Unadjusted;
    b.compounding = CompoundingConvention::Annual;

    const auto neg = BondPricer::price_with_rate(b, Date::parse_iso("2024-01-15"),
                                                 Decimal::from_string("-0.02"));
    EXPECT_GT(neg.dirty_price, neg.total_future_cashflows);

    const auto high = BondPricer::price_with_rate(b, Date::parse_iso("2024-01-15"),
                                                  Decimal::from_string("0.30"));
    EXPECT_LT(high.dirty_price, Decimal::from_int(600));

    YieldCurve strict_curve(
        "STRICT_2Y_5Y", 1, "USD", CompoundingConvention::Annual,
        InterpolationMethod::Linear, ExtrapolationPolicy::Reject,
        {
            {.tenor_years = Decimal::from_int(2), .rate = Decimal::from_string("0.04")},
            {.tenor_years = Decimal::from_int(5), .rate = Decimal::from_string("0.05")},
        });
    auto snap = std::make_shared<const MarketDataSnapshot>(
        "SNAP-STRICT", 1, "EDGE_TEST", "2026-01-15T10:00:00Z", int64_t{1000}, int64_t{60},
        std::map<std::string, MarketRateQuote>{},
        std::map<std::string, YieldCurve>{{"STRICT_2Y_5Y", std::move(strict_curve)}});

    // 1-year and 3-year cash flows exceed [2Y, 5Y] domain -> Reject must throw MissingMarketDataError rather than fabricate!
    EXPECT_THROW((void)BondPricer::price_with_snapshot(
                     b, Date::parse_iso("2024-01-15"), snap, "STRICT_2Y_5Y", true, int64_t{1010}),
                 MissingMarketDataError);

    // Stale snapshot exceeds max_staleness_seconds = 60 -> StaleMarketDataError
    EXPECT_THROW((void)BondPricer::price_with_snapshot(
                     b, Date::parse_iso("2024-01-15"), snap, "STRICT_2Y_5Y", true, int64_t{1200}),
                 StaleMarketDataError);

    // Missing curve ID -> MissingMarketDataError
    EXPECT_THROW((void)BondPricer::price_with_snapshot(
                     b, Date::parse_iso("2024-01-15"), snap, "UNKNOWN_CURVE", true, int64_t{1010}),
                 MissingMarketDataError);
}

TEST(EdgeCaseTest, RejectInvalidDatesTermsNonPositiveTargetPriceAndDependencyOutages) {
    EXPECT_THROW((void)Date::parse_iso("2023-02-29"), InvalidDateError);
    EXPECT_THROW((void)Date::parse_iso("2024-13-01"), InvalidDateError);

    BondInstrument invalid;
    invalid.id = "BAD";
    invalid.face_value = Decimal::from_int(-100);
    invalid.issue_date = Date::parse_iso("2026-01-15");
    invalid.maturity_date = Date::parse_iso("2024-01-15");
    EXPECT_THROW(invalid.validate(), InvalidBondTermSheetError);

    BondInstrument valid;
    valid.id = "OK";
    valid.face_value = Decimal::from_int(1000);
    valid.coupon_rate = Decimal::from_string("0.05");
    valid.issue_date = Date::parse_iso("2024-01-15");
    valid.maturity_date = Date::parse_iso("2026-01-15");
    const auto sched = CashFlowGenerator::generate(valid);
    EXPECT_THROW((void)BondPricer::calculate_ytm(valid, Date::parse_iso("2024-01-15"),
                                                 Decimal::from_int(-10), sched),
                 PricingError);
    EXPECT_THROW((void)BondPricer::price_with_rate(valid, Date::parse_iso("2026-01-15"),
                                                   Decimal::from_string("0.05")),
                 PricingError);

    // Dependency outages fail cleanly or degrade without silent corruption
    RedisPricingCache dead_redis(RedisConfig{
        .host = "127.0.0.1", .port = 59997, .connect_timeout_ms = 30, .command_timeout_ms = 30});
    EXPECT_FALSE(dead_redis.ping());
    EXPECT_EQ(dead_redis.get("missing"), std::nullopt);

    PostgresRepository dead_pg(PostgresConfig{
        .connection_string = "host=127.0.0.1 port=59996 dbname=yubi connect_timeout=1",
        .acquire_timeout_ms = 200});
    EXPECT_THROW((void)dead_pg.get_bond("ANY"), DatabaseUnavailableError);
}

TEST(EdgeCaseTest, NumericalStabilityTinyYieldLargeFaceAndDeterminism) {
    BondInstrument large_bond;
    large_bond.id = "EDGE-LARGE-1B";
    large_bond.bond_type = BondType::FixedRate;
    large_bond.face_value = Decimal::from_int(1000000000);  // $1B notional
    large_bond.coupon_rate = Decimal::from_string("0.0005");  // 5 bps coupon
    large_bond.issue_date = Date::parse_iso("2024-01-15");
    large_bond.maturity_date = Date::parse_iso("2034-01-15");
    large_bond.coupon_frequency = CouponFrequency::Semiannual;
    large_bond.day_count = DayCountConvention::Act365F;
    large_bond.business_day_convention = BusinessDayConvention::Unadjusted;
    large_bond.compounding = CompoundingConvention::Semiannual;

    const Date settle = Date::parse_iso("2026-04-10");
    const Decimal tiny_yield = Decimal::from_string("0.000001");  // 0.01 bps
    const auto baseline = BondPricer::price_with_rate(large_bond, settle, tiny_yield);
    EXPECT_GT(baseline.dirty_price, large_bond.face_value);

    // 100 repeated identical evaluations must be bit-identical
    for (int i = 0; i < 100; ++i) {
        const auto run = BondPricer::price_with_rate(large_bond, settle, tiny_yield);
        EXPECT_EQ(run.clean_price.raw(), baseline.clean_price.raw());
        EXPECT_EQ(run.dirty_price.raw(), baseline.dirty_price.raw());
        EXPECT_EQ(run.accrued_interest.raw(), baseline.accrued_interest.raw());
        EXPECT_EQ(run.ytm.raw(), baseline.ytm.raw());
        EXPECT_EQ(run.dv01.raw(), baseline.dv01.raw());
    }
}

TEST(EdgeCaseTest, SettlementBeforeIssueAndBdcShiftedCouponPayment) {
    BondInstrument bond;
    bond.id = "EDGE-BDC-SHIFT";
    bond.bond_type = BondType::FixedRate;
    bond.face_value = Decimal::from_int(1000);
    bond.coupon_rate = Decimal::from_string("0.05");
    bond.issue_date = Date::parse_iso("2024-01-15");
    bond.maturity_date = Date::parse_iso("2027-01-15");
    bond.coupon_frequency = CouponFrequency::Semiannual;
    bond.day_count = DayCountConvention::Act365F;
    bond.business_day_convention = BusinessDayConvention::Following;
    bond.compounding = CompoundingConvention::Semiannual;

    // Pricing before issue date must be rejected
    EXPECT_THROW((void)BondPricer::price_with_rate(bond, Date::parse_iso("2024-01-14"),
                                                   Decimal::from_string("0.05")),
                 PricingError);

    // 2026-07-15 is Wednesday; mark it as a holiday so payment shifts to 2026-07-16
    HolidayCalendar cal("CUSTOM", {Date::parse_iso("2026-07-15")});
    const auto res = BondPricer::price_with_rate(
        bond, Date::parse_iso("2026-07-15"), Decimal::from_string("0.05"), "SNAP-BDC", 1, cal);
    EXPECT_GT(res.accrued_interest, Decimal::zero());
    EXPECT_EQ(res.dirty_price, res.clean_price.add(res.accrued_interest));
}

}  // namespace

