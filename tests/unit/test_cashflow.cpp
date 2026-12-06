#include <gtest/gtest.h>

#include <boost/multiprecision/cpp_dec_float.hpp>

#include "cashflow/cashflow.hpp"

namespace {

using boost::multiprecision::cpp_dec_float_50;
using yubi::cashflow::CashFlowGenerator;
using yubi::cashflow::CashFlowPeriod;
using yubi::cashflow::InvalidScheduleError;
using yubi::day_count::BusinessDayConvention;
using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::DayCountConvention;
using yubi::day_count::HolidayCalendar;
using yubi::pricing::BondInstrument;
using yubi::pricing::BondType;
using yubi::pricing::CompoundingConvention;
using yubi::pricing::Decimal;
using yubi::pricing::InvalidBondTermSheetError;
using yubi::pricing::StubConvention;

BondInstrument make_sample_fixed_bond() {
    BondInstrument bond;
    bond.id = "UST-2026-5PCT";
    bond.bond_type = BondType::FixedRate;
    bond.face_value = Decimal::from_int(1000);
    bond.coupon_rate = Decimal::from_string("0.05");
    bond.issue_date = Date::parse_iso("2024-01-15");
    bond.maturity_date = Date::parse_iso("2026-01-15");
    bond.coupon_frequency = CouponFrequency::Semiannual;
    bond.day_count = DayCountConvention::ActActICMA;
    bond.business_day_convention = BusinessDayConvention::Following;
    bond.compounding = CompoundingConvention::Semiannual;
    bond.currency = "USD";
    return bond;
}

TEST(CashFlowTest, RegularSchedulesAcrossAllFrequencies) {
    // Semiannual 2-year bond -> 4 periods, each coupon = 1000 * 0.05 * 0.5 = 25
    const BondInstrument semi = make_sample_fixed_bond();
    const auto semi_cf = CashFlowGenerator::generate(semi);
    ASSERT_EQ(semi_cf.size(), 4U);
    for (std::size_t i = 0; i < semi_cf.size(); ++i) {
        EXPECT_FALSE(semi_cf[i].is_irregular);
        EXPECT_EQ(semi_cf[i].coupon_amount, Decimal::from_int(25));
        if (i + 1 < semi_cf.size()) {
            EXPECT_EQ(semi_cf[i].principal_amount, Decimal::zero());
            EXPECT_EQ(semi_cf[i].total_amount, Decimal::from_int(25));
        } else {
            EXPECT_EQ(semi_cf[i].principal_amount, Decimal::from_int(1000));
            EXPECT_EQ(semi_cf[i].total_amount, Decimal::from_int(1025));
        }
    }

    // Annual 2-year -> 2 periods
    BondInstrument annual = semi;
    annual.coupon_frequency = CouponFrequency::Annual;
    annual.compounding = CompoundingConvention::Annual;
    const auto annual_cf = CashFlowGenerator::generate(annual);
    ASSERT_EQ(annual_cf.size(), 2U);
    EXPECT_EQ(annual_cf[0].coupon_amount, Decimal::from_int(50));
    EXPECT_EQ(annual_cf[1].total_amount, Decimal::from_int(1050));

    // Quarterly 1-year -> 4 periods
    BondInstrument qtr = semi;
    qtr.maturity_date = Date::parse_iso("2025-01-15");
    qtr.coupon_frequency = CouponFrequency::Quarterly;
    qtr.compounding = CompoundingConvention::Quarterly;
    const auto qtr_cf = CashFlowGenerator::generate(qtr);
    ASSERT_EQ(qtr_cf.size(), 4U);
    EXPECT_EQ(qtr_cf[0].coupon_amount, Decimal::from_string("12.5"));

    // Monthly 1-year -> 12 periods
    BondInstrument mon = semi;
    mon.maturity_date = Date::parse_iso("2025-01-15");
    mon.coupon_frequency = CouponFrequency::Monthly;
    mon.compounding = CompoundingConvention::Monthly;
    const auto mon_cf = CashFlowGenerator::generate(mon);
    ASSERT_EQ(mon_cf.size(), 12U);
    // Each monthly period equals 1/12 rounded to 10^-12 ("0.083333333333"),
    // so summing 12 rounded 1/12 fractions matches 1.0 within 12 * 0.5e-12.
    Decimal sum_yf = Decimal::zero();
    for (const auto& cf : mon_cf) {
        EXPECT_EQ(cf.year_fraction, Decimal::one().div_int(12));
        sum_yf += cf.year_fraction;
    }
    EXPECT_LE((sum_yf - Decimal::one()).abs(), Decimal::from_scaled(6));
}

TEST(CashFlowTest, ZeroCouponAndCustomRedemption) {
    BondInstrument zcb;
    zcb.id = "ZCB-2029";
    zcb.bond_type = BondType::ZeroCoupon;
    zcb.face_value = Decimal::from_int(1000);
    zcb.coupon_rate = Decimal::zero();
    zcb.redemption_value = Decimal::from_int(1050);
    zcb.issue_date = Date::parse_iso("2024-01-15");
    zcb.maturity_date = Date::parse_iso("2029-01-15");
    zcb.coupon_frequency = CouponFrequency::Zero;
    zcb.day_count = DayCountConvention::Act365F;
    zcb.business_day_convention = BusinessDayConvention::Unadjusted;

    const auto flows = CashFlowGenerator::generate(zcb);
    ASSERT_EQ(flows.size(), 1U);
    EXPECT_EQ(flows[0].payment_date, Date::parse_iso("2029-01-15"));
    EXPECT_EQ(flows[0].coupon_amount, Decimal::zero());
    EXPECT_EQ(flows[0].principal_amount, Decimal::from_int(1050));
    EXPECT_EQ(flows[0].total_amount, Decimal::from_int(1050));
}

TEST(CashFlowTest, LeapYearEndOfMonthSchedule) {
    BondInstrument eom_bond = make_sample_fixed_bond();
    eom_bond.issue_date = Date::parse_iso("2024-02-29");
    eom_bond.maturity_date = Date::parse_iso("2026-02-28");
    eom_bond.end_of_month = true;
    eom_bond.business_day_convention = BusinessDayConvention::Unadjusted;

    const auto flows = CashFlowGenerator::generate(eom_bond);
    ASSERT_EQ(flows.size(), 4U);
    EXPECT_EQ(flows[0].accrual_start, Date::parse_iso("2024-02-29"));
    EXPECT_EQ(flows[0].accrual_end, Date::parse_iso("2024-08-31"));
    EXPECT_EQ(flows[1].accrual_end, Date::parse_iso("2025-02-28"));
    EXPECT_EQ(flows[2].accrual_end, Date::parse_iso("2025-08-31"));
    EXPECT_EQ(flows[3].accrual_end, Date::parse_iso("2026-02-28"));
    for (const auto& f : flows) {
        EXPECT_FALSE(f.is_irregular);
        EXPECT_EQ(f.year_fraction, Decimal::from_string("0.5"));
    }
}

TEST(CashFlowTest, IrregularFrontAndBackStubsWithBoostParity) {
    // Short front stub: issue 2024-03-01, maturity 2025-07-01, semiannual ->
    // periods: [2024-03-01, 2024-07-01] (stub), [2024-07-01, 2025-01-01], [2025-01-01, 2025-07-01]
    BondInstrument short_front = make_sample_fixed_bond();
    short_front.issue_date = Date::parse_iso("2024-03-01");
    short_front.maturity_date = Date::parse_iso("2025-07-01");
    short_front.stub_convention = StubConvention::ShortFront;
    short_front.business_day_convention = BusinessDayConvention::Unadjusted;

    const auto sf_flows = CashFlowGenerator::generate(short_front);
    ASSERT_EQ(sf_flows.size(), 3U);
    EXPECT_TRUE(sf_flows[0].is_irregular);
    EXPECT_FALSE(sf_flows[1].is_irregular);
    EXPECT_FALSE(sf_flows[2].is_irregular);
    EXPECT_EQ(sf_flows[0].accrual_end, Date::parse_iso("2024-07-01"));

    // Verify stub coupon against Boost 50-digit reference: 1000 * 0.05 * (122 / (2 * 182))
    const cpp_dec_float_50 ref_stub =
        cpp_dec_float_50(1000) * cpp_dec_float_50("0.05") *
        (cpp_dec_float_50(122) / (cpp_dec_float_50(2) * cpp_dec_float_50(182)));
    const cpp_dec_float_50 actual_stub(sf_flows[0].coupon_amount.to_string());
    EXPECT_LT(boost::multiprecision::abs(actual_stub - ref_stub), cpp_dec_float_50("1e-9"));

    // Long front stub merges stub with first regular period: [2024-03-01, 2025-01-01], [2025-01-01, 2025-07-01]
    BondInstrument long_front = short_front;
    long_front.stub_convention = StubConvention::LongFront;
    const auto lf_flows = CashFlowGenerator::generate(long_front);
    ASSERT_EQ(lf_flows.size(), 2U);
    EXPECT_TRUE(lf_flows[0].is_irregular);
    EXPECT_EQ(lf_flows[0].accrual_end, Date::parse_iso("2025-01-01"));

    // Short back stub: issue 2024-01-01, maturity 2025-03-01 ->
    // [2024-01-01, 2024-07-01], [2024-07-01, 2025-01-01], [2025-01-01, 2025-03-01]
    BondInstrument short_back = make_sample_fixed_bond();
    short_back.issue_date = Date::parse_iso("2024-01-01");
    short_back.maturity_date = Date::parse_iso("2025-03-01");
    short_back.stub_convention = StubConvention::ShortBack;
    short_back.business_day_convention = BusinessDayConvention::Unadjusted;

    const auto sb_flows = CashFlowGenerator::generate(short_back);
    ASSERT_EQ(sb_flows.size(), 3U);
    EXPECT_FALSE(sb_flows[0].is_irregular);
    EXPECT_TRUE(sb_flows[2].is_irregular);
    EXPECT_TRUE(sb_flows[2].is_back_stub);
    EXPECT_EQ(sb_flows[2].accrual_start, Date::parse_iso("2025-01-01"));
    EXPECT_EQ(sb_flows[2].accrual_end, Date::parse_iso("2025-03-01"));
}

TEST(CashFlowTest, ExplicitStubDatesAndHolidayAdjustments) {
    BondInstrument bond = make_sample_fixed_bond();
    bond.issue_date = Date::parse_iso("2024-02-01");
    bond.first_coupon_date = Date::parse_iso("2024-07-04");  // US holiday -> shifts to 2024-07-05
    bond.maturity_date = Date::parse_iso("2025-07-04");
    bond.business_day_convention = BusinessDayConvention::Following;

    const HolidayCalendar cal = HolidayCalendar::us_nyse_sample(2024, 2026);
    const auto flows = CashFlowGenerator::generate(bond, cal);
    ASSERT_EQ(flows.size(), 3U);
    EXPECT_TRUE(flows[0].is_irregular);
    EXPECT_EQ(flows[0].accrual_end, Date::parse_iso("2024-07-04"));
    EXPECT_EQ(flows[0].payment_date, Date::parse_iso("2024-07-05"));
    EXPECT_EQ(flows[2].payment_date, Date::parse_iso("2025-07-07"));  // 2025-07-04 Fri holiday -> Mon

    // Reject duplicate payment dates caused by BDC adjustment
    BondInstrument colliding = make_sample_fixed_bond();
    colliding.issue_date = Date::parse_iso("2024-08-30");
    colliding.first_coupon_date = Date::parse_iso("2024-08-31");  // Sat -> Mon 2024-09-02
    colliding.maturity_date = Date::parse_iso("2024-09-01");      // Sun -> Mon 2024-09-02
    colliding.penultimate_coupon_date = Date::parse_iso("2024-08-31");
    colliding.business_day_convention = BusinessDayConvention::Following;
    EXPECT_THROW((void)CashFlowGenerator::generate(colliding), InvalidScheduleError);
}

TEST(CashFlowTest, RejectInvalidTermSheets) {
    {
        BondInstrument bad = make_sample_fixed_bond();
        bad.id = "";
        EXPECT_THROW((void)CashFlowGenerator::generate(bad), InvalidBondTermSheetError);
    }
    {
        BondInstrument bad = make_sample_fixed_bond();
        bad.face_value = Decimal::zero();
        EXPECT_THROW((void)CashFlowGenerator::generate(bad), InvalidBondTermSheetError);
    }
    {
        BondInstrument bad = make_sample_fixed_bond();
        bad.coupon_rate = Decimal::from_string("-0.01");
        EXPECT_THROW((void)CashFlowGenerator::generate(bad), InvalidBondTermSheetError);
    }
    {
        BondInstrument bad = make_sample_fixed_bond();
        bad.maturity_date = bad.issue_date;
        EXPECT_THROW((void)CashFlowGenerator::generate(bad), InvalidBondTermSheetError);
    }
    {
        BondInstrument bad = make_sample_fixed_bond();
        bad.pricing_date = bad.issue_date.add_days(-1);
        EXPECT_THROW((void)CashFlowGenerator::generate(bad), InvalidBondTermSheetError);
    }
    {
        BondInstrument bad = make_sample_fixed_bond();
        bad.bond_type = BondType::ZeroCoupon;
        EXPECT_THROW((void)CashFlowGenerator::generate(bad), InvalidBondTermSheetError);
    }
    {
        BondInstrument bad = make_sample_fixed_bond();
        bad.currency = "usd";
        EXPECT_THROW((void)CashFlowGenerator::generate(bad), InvalidBondTermSheetError);
    }
    {
        BondInstrument bad = make_sample_fixed_bond();
        bad.first_coupon_date = Date::parse_iso("2024-05-10");  // misaligned with Jan-15/Jul-15
        EXPECT_THROW((void)CashFlowGenerator::generate(bad), InvalidScheduleError);
    }
}

}  // namespace

