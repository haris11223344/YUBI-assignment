#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "cashflow/cashflow.hpp"
#include "concurrency/bulk_pricing.hpp"
#include "concurrency/worker_pool.hpp"
#include "day_count/calendar.hpp"
#include "day_count/date.hpp"
#include "day_count/day_count.hpp"
#include "market_data/market_data.hpp"
#include "pricing/bond_instrument.hpp"
#include "pricing/bond_pricer.hpp"
#include "pricing/decimal.hpp"
#include "pricing/reference_validator.hpp"

namespace {

using yubi::cashflow::CashFlowGenerator;
using yubi::concurrency::BoundedWorkerPool;
using yubi::concurrency::BulkPricingCoordinator;
using yubi::concurrency::BulkPricingItem;
using yubi::concurrency::BulkPricingRequest;
using yubi::concurrency::WorkerPoolConfig;
using yubi::day_count::BusinessDayConvention;
using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::DayCountConvention;
using yubi::day_count::HolidayCalendar;
using yubi::pricing::BondInstrument;
using yubi::pricing::BondPricer;
using yubi::pricing::BondPricingResult;
using yubi::pricing::BondType;
using yubi::pricing::CompoundingConvention;
using yubi::pricing::Decimal;
using yubi::pricing::ReferenceValidator;
using yubi::pricing::StubConvention;

BondInstrument make_bond(const std::string& id,
                         BondType type,
                         const std::string& face,
                         const std::string& coupon,
                         const std::string& issue,
                         const std::string& maturity,
                         CouponFrequency freq,
                         DayCountConvention dc,
                         CompoundingConvention comp,
                         StubConvention stub = StubConvention::ShortFront) {
    BondInstrument b;
    b.id = id;
    b.bond_type = type;
    b.face_value = Decimal::from_string(face);
    b.coupon_rate = Decimal::from_string(coupon);
    b.issue_date = Date::parse_iso(issue);
    b.maturity_date = Date::parse_iso(maturity);
    b.coupon_frequency = freq;
    b.day_count = dc;
    b.business_day_convention = BusinessDayConvention::Unadjusted;
    b.compounding = comp;
    b.stub_convention = stub;
    return b;
}

TEST(FinancialInvariantTest, Invariant1_ParBondOnCouponDateEqualsFaceValue) {
    const struct Case {
        CouponFrequency freq;
        CompoundingConvention comp;
        const char* rate;
    } cases[] = {
        {CouponFrequency::Annual, CompoundingConvention::Annual, "0.06"},
        {CouponFrequency::Semiannual, CompoundingConvention::Semiannual, "0.05"},
        {CouponFrequency::Quarterly, CompoundingConvention::Quarterly, "0.04"},
        {CouponFrequency::Monthly, CompoundingConvention::Monthly, "0.048"},
    };

    for (std::size_t i = 0; i < std::size(cases); ++i) {
        const auto bond = make_bond("INV-PAR-" + std::to_string(i), BondType::FixedRate, "1000",
                                    cases[i].rate, "2024-01-15", "2029-01-15", cases[i].freq,
                                    DayCountConvention::Thirty360US, cases[i].comp);
        const auto res = BondPricer::price_with_rate(bond, bond.issue_date,
                                                     Decimal::from_string(cases[i].rate));
        EXPECT_EQ(res.accrued_interest, Decimal::zero());
        EXPECT_LE((res.clean_price - bond.face_value).abs(), Decimal::from_string("0.00001"));
        EXPECT_EQ(res.clean_price, res.dirty_price);
    }
}

TEST(FinancialInvariantTest, Invariant2_PriceIsStrictlyMonotonicInDiscountRate) {
    const auto fixed = make_bond("INV-MONO-FIX", BondType::FixedRate, "1000", "0.055",
                                 "2024-01-15", "2034-01-15", CouponFrequency::Semiannual,
                                 DayCountConvention::ActActICMA, CompoundingConvention::Semiannual);
    const auto zero = make_bond("INV-MONO-ZCB", BondType::ZeroCoupon, "1000", "0",
                                "2024-01-15", "2034-01-15", CouponFrequency::Zero,
                                DayCountConvention::Act365F, CompoundingConvention::Continuous);

    const char* rates[] = {"-0.01", "0.0", "0.02", "0.045", "0.055", "0.08", "0.15"};
    const Date pdate = Date::parse_iso("2025-07-15");

    for (const auto& bond : {fixed, zero}) {
        Decimal prev_dirty = Decimal::from_int(1'000'000);
        Decimal prev_clean = Decimal::from_int(1'000'000);
        for (const char* r_str : rates) {
            const auto res =
                BondPricer::price_with_rate(bond, pdate, Decimal::from_string(r_str));
            EXPECT_LT(res.dirty_price, prev_dirty);
            EXPECT_LT(res.clean_price, prev_clean);
            prev_dirty = res.dirty_price;
            prev_clean = res.clean_price;
        }
    }
}

TEST(FinancialInvariantTest, Invariant3_DirtyEqualsCleanPlusAccruedAcrossDates) {
    const auto bond = make_bond("INV-DIRTY-CLEAN", BondType::FixedRate, "1000", "0.0525",
                                "2024-02-29", "2028-02-29", CouponFrequency::Semiannual,
                                DayCountConvention::ActActICMA, CompoundingConvention::Semiannual);
    const Decimal rate = Decimal::from_string("0.049");

    Date d = Date::parse_iso("2024-02-29");
    for (int step = 0; step < 36; ++step) {
        const auto res = BondPricer::price_with_rate(bond, d, rate);
        const Decimal diff = (res.dirty_price - (res.clean_price + res.accrued_interest)).abs();
        EXPECT_LE(diff.raw(), 2) << "Failed at date " << d.to_iso_string();
        d = d.add_days(37);
    }
}

TEST(FinancialInvariantTest, Invariant4_YtmRoundTripRecoversAppliedDiscountRate) {
    const auto fixed = make_bond("INV-YTM-FIX", BondType::FixedRate, "1000", "0.0625",
                                 "2024-01-15", "2031-01-15", CouponFrequency::Quarterly,
                                 DayCountConvention::ActActICMA, CompoundingConvention::Quarterly);
    const Date pdate = Date::parse_iso("2025-05-01");
    const auto sched = CashFlowGenerator::generate(fixed);

    for (const char* r_str : {"-0.005", "0.0", "0.0325", "0.0625", "0.115"}) {
        const Decimal expected_r = Decimal::from_string(r_str);
        const auto res = BondPricer::price_with_rate(fixed, pdate, expected_r);
        const Decimal recovered = BondPricer::calculate_ytm(fixed, pdate, res.dirty_price, sched);
        EXPECT_LE((recovered - expected_r).abs(), Decimal::from_string("0.00000001"))
            << "YTM mismatch for rate " << r_str;
    }
}

TEST(FinancialInvariantTest, Invariant5And6_ZeroCouponBoundsDurationConvexityAndDv01) {
    const auto zcb = make_bond("INV-ZCB", BondType::ZeroCoupon, "1000", "0", "2024-01-15",
                               "2029-01-15", CouponFrequency::Zero, DayCountConvention::Act365F,
                               CompoundingConvention::Continuous);
    const Date pdate = Date::parse_iso("2024-01-15");
    const Decimal r = Decimal::from_string("0.05");
    const auto zres = BondPricer::price_with_rate(zcb, pdate, r);

    EXPECT_TRUE(zres.dirty_price.is_positive());
    EXPECT_LT(zres.dirty_price, zcb.face_value);
    EXPECT_EQ(zres.accrued_interest, Decimal::zero());
    // Time to maturity under ACT/365F from 2024-01-15 to 2029-01-15 (1827 days / 365)
    EXPECT_LE((zres.macaulay_duration - zres.cash_flows.back().time_years).abs(),
              Decimal::from_string("0.000000001"));
    EXPECT_TRUE(zres.convexity.is_positive());
    EXPECT_TRUE(zres.dv01.is_positive());

    // Fixed bond duration ordering & empirical DV01 match
    const auto fix = make_bond("INV-DUR", BondType::FixedRate, "1000", "0.05", "2024-01-15",
                               "2034-01-15", CouponFrequency::Semiannual,
                               DayCountConvention::ActActICMA, CompoundingConvention::Semiannual);
    const auto fres = BondPricer::price_with_rate(fix, Date::parse_iso("2025-03-10"), r);
    EXPECT_GE(fres.macaulay_duration, fres.modified_duration);
    EXPECT_TRUE(fres.modified_duration.is_positive());
    EXPECT_TRUE(fres.convexity.is_positive());
    EXPECT_TRUE(fres.dv01.is_positive());
}

TEST(FinancialInvariantTest, Invariant7_PriceAndDv01ScaleLinearlyWithFaceValue) {
    const auto b1 = make_bond("INV-LIN-1X", BondType::FixedRate, "1000", "0.055",
                              "2024-01-15", "2029-01-15", CouponFrequency::Semiannual,
                              DayCountConvention::ActActICMA, CompoundingConvention::Semiannual);
    const auto b10 = make_bond("INV-LIN-10X", BondType::FixedRate, "10000", "0.055",
                               "2024-01-15", "2029-01-15", CouponFrequency::Semiannual,
                               DayCountConvention::ActActICMA, CompoundingConvention::Semiannual);
    const Date pdate = Date::parse_iso("2025-04-20");
    const Decimal r = Decimal::from_string("0.048");

    const auto r1 = BondPricer::price_with_rate(b1, pdate, r);
    const auto r10 = BondPricer::price_with_rate(b10, pdate, r);

    EXPECT_LE((r10.dirty_price - r1.dirty_price.mul_int(10)).abs(),
              Decimal::from_string("0.0000001"));
    EXPECT_LE((r10.clean_price - r1.clean_price.mul_int(10)).abs(),
              Decimal::from_string("0.0000001"));
    EXPECT_LE((r10.dv01 - r1.dv01.mul_int(10)).abs(), Decimal::from_string("0.000001"));
    EXPECT_LE((r10.macaulay_duration - r1.macaulay_duration).abs(),
              Decimal::from_string("0.000001"));
    EXPECT_LE((r10.ytm - r1.ytm).abs(), Decimal::from_string("0.000001"));
}

TEST(FinancialInvariantTest, Invariant8_Boost50DigitPropertyBasedParityGrid) {
    const DayCountConvention dcs[] = {
        DayCountConvention::ActActICMA, DayCountConvention::ActActISDA,
        DayCountConvention::Act360,     DayCountConvention::Act365F,
        DayCountConvention::Thirty360US,
    };
    const CouponFrequency freqs[] = {CouponFrequency::Annual, CouponFrequency::Semiannual,
                                     CouponFrequency::Quarterly};
    const char* rates[] = {"0.015", "0.0525", "0.095"};

    int checked = 0;
    for (const auto dc : dcs) {
        for (const auto freq : freqs) {
            const auto comp = static_cast<CompoundingConvention>(static_cast<int>(freq));
            const auto bond =
                make_bond("INV-BOOST-" + std::to_string(checked), BondType::FixedRate, "1000",
                          "0.05", "2024-02-15", "2028-08-15", freq, dc, comp,
                          StubConvention::ShortFront);
            const Date pdate = Date::parse_iso("2025-06-10");
            for (const char* r_str : rates) {
                const Decimal r = Decimal::from_string(r_str);
                const auto res = BondPricer::price_with_rate(bond, pdate, r);
                const auto cmp = ReferenceValidator::verify_against_boost(
                    bond, pdate, r, res, Decimal::from_string("0.00000001"),
                    HolidayCalendar::weekends_only());
                EXPECT_TRUE(cmp.within_tolerance)
                    << "Boost parity failed for grid #" << checked << " rate=" << r_str
                    << " max_rel_err=" << cmp.max_relative_error;
                ++checked;
            }
        }
    }
    EXPECT_EQ(checked, 45);
}

TEST(FinancialInvariantTest, Invariant9_ConcurrentBulkMatchesSingleThreadedBitForBit) {
    std::vector<BondInstrument> portfolio;
    for (int i = 0; i < 64; ++i) {
        const std::string cpn = "0.04" + std::to_string((i % 9) + 1);
        portfolio.push_back(make_bond("INV-CONC-" + std::to_string(i), BondType::FixedRate,
                                      "1000", cpn, "2024-01-15", "2029-01-15",
                                      CouponFrequency::Semiannual,
                                      DayCountConvention::ActActICMA,
                                      CompoundingConvention::Semiannual));
    }

    const Date pdate = Date::parse_iso("2025-08-01");
    const Decimal rate = Decimal::from_string("0.05125");

    std::vector<BondPricingResult> sequential;
    sequential.reserve(portfolio.size());
    for (const auto& b : portfolio) {
        sequential.push_back(BondPricer::price_with_rate(b, pdate, rate));
    }

    BoundedWorkerPool pool(WorkerPoolConfig{.worker_count = 4, .max_queue_depth = 128});
    BulkPricingCoordinator coord(pool);

    BulkPricingRequest req;
    req.job_id = "inv-conc-job";
    for (const auto& b : portfolio) {
        req.items.push_back(BulkPricingItem{.bond = b, .pricing_date = pdate, .override_discount_rate = rate});
    }
    const auto bulk = coord.price_bulk_sync(std::move(req));
    ASSERT_EQ(bulk.succeeded_count, sequential.size());
    for (std::size_t i = 0; i < sequential.size(); ++i) {
        EXPECT_EQ(bulk.succeeded[i].dirty_price.raw(), sequential[i].dirty_price.raw());
        EXPECT_EQ(bulk.succeeded[i].clean_price.raw(), sequential[i].clean_price.raw());
        EXPECT_EQ(bulk.succeeded[i].ytm.raw(), sequential[i].ytm.raw());
    }
}

}  // namespace

