#include <gtest/gtest.h>

#include <memory>

#include "pricing/bond_pricer.hpp"
#include "pricing/reference_validator.hpp"

namespace {

using yubi::cashflow::CashFlowGenerator;
using yubi::day_count::BusinessDayConvention;
using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::DayCountConvention;
using yubi::market_data::ExtrapolationPolicy;
using yubi::market_data::InterpolationMethod;
using yubi::market_data::MarketDataSnapshot;
using yubi::market_data::MarketRateQuote;
using yubi::market_data::StaleMarketDataError;
using yubi::market_data::YieldCurve;
using yubi::pricing::BondInstrument;
using yubi::pricing::BondPricer;
using yubi::pricing::BondPricingResult;
using yubi::pricing::BondType;
using yubi::pricing::CompoundingConvention;
using yubi::pricing::Decimal;
using yubi::pricing::PricingError;
using yubi::pricing::ReferenceComparison;
using yubi::pricing::ReferenceValidator;

BondInstrument make_par_bond() {
    BondInstrument bond;
    bond.id = "UST-5Y-PAR";
    bond.bond_type = BondType::FixedRate;
    bond.face_value = Decimal::from_int(1000);
    bond.coupon_rate = Decimal::from_string("0.05");
    bond.issue_date = Date::parse_iso("2024-01-15");
    bond.maturity_date = Date::parse_iso("2029-01-15");
    bond.coupon_frequency = CouponFrequency::Semiannual;
    bond.day_count = DayCountConvention::ActActICMA;
    bond.business_day_convention = BusinessDayConvention::Unadjusted;
    bond.compounding = CompoundingConvention::Semiannual;
    bond.currency = "USD";
    return bond;
}

TEST(BondPricerTest, ParBondOnCouponDateMatchesFaceValueAndBoostReference) {
    const BondInstrument bond = make_par_bond();
    const Date pricing_date = Date::parse_iso("2024-01-15");
    const Decimal rate = Decimal::from_string("0.05");

    const BondPricingResult res = BondPricer::price_with_rate(bond, pricing_date, rate);
    EXPECT_EQ(res.accrued_interest, Decimal::zero());
    EXPECT_LE((res.clean_price - Decimal::from_int(1000)).abs(),
              Decimal::from_string("0.0000001"));
    EXPECT_EQ(res.clean_price, res.dirty_price);
    EXPECT_EQ(res.ytm, rate);
    EXPECT_EQ(res.cash_flows.size(), 10U);

    const ReferenceComparison cmp =
        ReferenceValidator::verify_against_boost(bond, pricing_date, rate, res);
    EXPECT_TRUE(cmp.within_tolerance) << "max_rel_err=" << cmp.max_relative_error;
}

TEST(BondPricerTest, MidPeriodCleanDirtyAccruedAndYtmRoundTrip) {
    const BondInstrument bond = make_par_bond();
    const Date pricing_date = Date::parse_iso("2024-04-15");
    const Decimal rate = Decimal::from_string("0.0625");

    const BondPricingResult res = BondPricer::price_with_rate(bond, pricing_date, rate);
    EXPECT_GT(res.accrued_interest, Decimal::zero());
    EXPECT_EQ(res.clean_price.add(res.accrued_interest), res.dirty_price);
    EXPECT_LT(res.clean_price, Decimal::from_int(1000));  // discount bond since y > c

    // Solve YTM back from computed dirty_price
    const auto schedule = CashFlowGenerator::generate(bond);
    const Decimal solved_ytm =
        BondPricer::calculate_ytm(bond, pricing_date, res.dirty_price, schedule);
    EXPECT_LE((solved_ytm - rate).abs(), Decimal::from_string("0.000000001"));

    const ReferenceComparison cmp =
        ReferenceValidator::verify_against_boost(bond, pricing_date, rate, res);
    EXPECT_TRUE(cmp.within_tolerance) << "max_rel_err=" << cmp.max_relative_error;
}

TEST(BondPricerTest, ZeroCouponContinuousAndNegativeRates) {
    BondInstrument zcb;
    zcb.id = "ZCB-5Y";
    zcb.bond_type = BondType::ZeroCoupon;
    zcb.face_value = Decimal::from_int(1000);
    zcb.coupon_rate = Decimal::zero();
    zcb.issue_date = Date::parse_iso("2024-01-01");
    zcb.maturity_date = Date::parse_iso("2029-01-01");
    zcb.coupon_frequency = CouponFrequency::Zero;
    zcb.day_count = DayCountConvention::Act365F;
    zcb.business_day_convention = BusinessDayConvention::Unadjusted;
    zcb.compounding = CompoundingConvention::Continuous;

    const Date pricing_date = Date::parse_iso("2024-01-01");
    const Decimal neg_rate = Decimal::from_string("-0.005");  // -50 bps

    const BondPricingResult res = BondPricer::price_with_rate(zcb, pricing_date, neg_rate);
    EXPECT_GT(res.dirty_price, Decimal::from_int(1000));
    EXPECT_EQ(res.accrued_interest, Decimal::zero());

    const auto schedule = CashFlowGenerator::generate(zcb);
    const Decimal solved_ytm =
        BondPricer::calculate_ytm(zcb, pricing_date, res.dirty_price, schedule);
    EXPECT_LE((solved_ytm - neg_rate).abs(), Decimal::from_string("0.000000001"));

    const ReferenceComparison cmp =
        ReferenceValidator::verify_against_boost(zcb, pricing_date, neg_rate, res);
    EXPECT_TRUE(cmp.within_tolerance) << "max_rel_err=" << cmp.max_relative_error;
}

TEST(BondPricerTest, CurvePricingSnapshotFreshnessAndMaturityRejection) {
    const BondInstrument bond = make_par_bond();
    const Date pricing_date = Date::parse_iso("2024-01-15");

    YieldCurve curve(
        "USD_CURVE",
        1,
        "USD",
        CompoundingConvention::Semiannual,
        InterpolationMethod::LogLinearDiscount,
        ExtrapolationPolicy::Reject,
        {
            {Decimal::from_string("0.25"), Decimal::from_string("0.042")},
            {Decimal::from_string("2.0"), Decimal::from_string("0.046")},
            {Decimal::from_string("5.5"), Decimal::from_string("0.052")},
        });

    auto snap = std::make_shared<const MarketDataSnapshot>(
        "SNAP-CURVE-1",
        3,
        "EVAL_FEED",
        "2024-01-15T10:00:00Z",
        1705312800,
        600,
        std::map<std::string, MarketRateQuote>{},
        std::map<std::string, YieldCurve>{{"USD_CURVE", curve}});

    const BondPricingResult res = BondPricer::price_with_snapshot(
        bond, pricing_date, snap, "USD_CURVE", true, 1705313000);

    EXPECT_EQ(res.snapshot_id, "SNAP-CURVE-1");
    EXPECT_EQ(res.snapshot_version, 3U);
    EXPECT_GT(res.ytm, Decimal::from_string("0.045"));
    EXPECT_LT(res.ytm, Decimal::from_string("0.053"));
    EXPECT_GT(res.dv01, Decimal::zero());

    // Stale snapshot rejected
    EXPECT_THROW((void)BondPricer::price_with_snapshot(
                     bond, pricing_date, snap, "USD_CURVE", true, 1705314000),
                 StaleMarketDataError);

    // Matured pricing_date rejected
    EXPECT_THROW((void)BondPricer::price_with_rate(
                     bond, Date::parse_iso("2029-01-15"), Decimal::from_string("0.05")),
                 PricingError);
}

}  // namespace

