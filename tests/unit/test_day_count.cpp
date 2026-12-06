#include <gtest/gtest.h>

#include <boost/multiprecision/cpp_dec_float.hpp>

#include "day_count/day_count.hpp"

namespace {

using boost::multiprecision::cpp_dec_float_50;
using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::day_count;
using yubi::day_count::DayCountContext;
using yubi::day_count::DayCountConvention;
using yubi::day_count::InvalidDayCountContextError;
using yubi::day_count::parse_day_count_convention;
using yubi::day_count::to_string;
using yubi::day_count::year_fraction;
using yubi::pricing::Decimal;

void expect_near_boost(const Decimal& actual,
                       const cpp_dec_float_50& expected,
                       const char* tolerance = "1e-11") {
    const cpp_dec_float_50 actual_ref(actual.to_string());
    const cpp_dec_float_50 diff = boost::multiprecision::abs(actual_ref - expected);
    EXPECT_LT(diff, cpp_dec_float_50(tolerance))
        << "Actual=" << actual.to_string() << ", Expected=" << expected.str(20);
}

TEST(DayCountTest, Act360AndAct365F) {
    const Date start = Date::parse_iso("2024-01-01");
    const Date end = Date::parse_iso("2025-01-01");  // 2024 is leap year -> 366 days

    EXPECT_EQ(day_count(start, end, DayCountConvention::Act360), 366);
    EXPECT_EQ(day_count(start, end, DayCountConvention::Act365F), 366);

    expect_near_boost(year_fraction(start, end, DayCountConvention::Act360),
                      cpp_dec_float_50(366) / cpp_dec_float_50(360));
    expect_near_boost(year_fraction(start, end, DayCountConvention::Act365F),
                      cpp_dec_float_50(366) / cpp_dec_float_50(365));

    // Zero and negative intervals
    EXPECT_EQ(year_fraction(start, start, DayCountConvention::Act360), Decimal::zero());
    EXPECT_EQ(year_fraction(end, start, DayCountConvention::Act360),
              -year_fraction(start, end, DayCountConvention::Act360));
    EXPECT_EQ(year_fraction(end, start, DayCountConvention::Act365F),
              -year_fraction(start, end, DayCountConvention::Act365F));
}

TEST(DayCountTest, Thirty360USBondBasis) {
    // 31st-day clamping rules
    EXPECT_EQ(day_count(Date::parse_iso("2024-01-31"),
                        Date::parse_iso("2024-03-31"),
                        DayCountConvention::Thirty360US),
              60);
    EXPECT_EQ(day_count(Date::parse_iso("2024-01-30"),
                        Date::parse_iso("2024-03-31"),
                        DayCountConvention::Thirty360US),
              60);
    // d1 = 29, so d2 = 31 stays 31 -> 2*30 + (31 - 29) = 62
    EXPECT_EQ(day_count(Date::parse_iso("2024-01-29"),
                        Date::parse_iso("2024-03-31"),
                        DayCountConvention::Thirty360US),
              62);

    // February end-of-month rule comparison
    const Date feb29 = Date::parse_iso("2024-02-29");
    const Date mar31 = Date::parse_iso("2024-03-31");
    DayCountContext no_eom;
    no_eom.thirty_360_eom = false;
    EXPECT_EQ(day_count(feb29, mar31, DayCountConvention::Thirty360US, no_eom), 32);

    DayCountContext with_eom;
    with_eom.thirty_360_eom = true;
    EXPECT_EQ(day_count(feb29, mar31, DayCountConvention::Thirty360US, with_eom), 30);
    EXPECT_EQ(year_fraction(feb29, mar31, DayCountConvention::Thirty360US, with_eom),
              Decimal::from_int(30).div_int(360));

    // Negative interval antisymmetry
    EXPECT_EQ(day_count(mar31, feb29, DayCountConvention::Thirty360US, with_eom), -30);
    EXPECT_EQ(year_fraction(mar31, feb29, DayCountConvention::Thirty360US, with_eom),
              -year_fraction(feb29, mar31, DayCountConvention::Thirty360US, with_eom));
}

TEST(DayCountTest, ActActISDA) {
    // Full non-leap year and full leap year both equal 1.0
    EXPECT_EQ(year_fraction(Date::parse_iso("2023-01-01"),
                            Date::parse_iso("2024-01-01"),
                            DayCountConvention::ActActISDA),
              Decimal::one());
    EXPECT_EQ(year_fraction(Date::parse_iso("2024-01-01"),
                            Date::parse_iso("2025-01-01"),
                            DayCountConvention::ActActISDA),
              Decimal::one());

    // Spanning non-leap 2023 and leap 2024: 184/365 + 182/366
    const Date s1 = Date::parse_iso("2023-07-01");
    const Date e1 = Date::parse_iso("2024-07-01");
    const cpp_dec_float_50 expected1 =
        cpp_dec_float_50(184) / cpp_dec_float_50(365) +
        cpp_dec_float_50(182) / cpp_dec_float_50(366);
    expect_near_boost(year_fraction(s1, e1, DayCountConvention::ActActISDA), expected1);

    // Multi-year span (2022-03-15 -> 2025-09-20):
    // 2022: 292/365, 2023: 1, 2024: 1, 2025: 262/365
    const Date s2 = Date::parse_iso("2022-03-15");
    const Date e2 = Date::parse_iso("2025-09-20");
    const cpp_dec_float_50 expected2 =
        cpp_dec_float_50(292) / cpp_dec_float_50(365) + cpp_dec_float_50(2) +
        cpp_dec_float_50(262) / cpp_dec_float_50(365);
    expect_near_boost(year_fraction(s2, e2, DayCountConvention::ActActISDA), expected2);

    // Negative interval
    EXPECT_EQ(year_fraction(e1, s1, DayCountConvention::ActActISDA),
              -year_fraction(s1, e1, DayCountConvention::ActActISDA));
}

TEST(DayCountTest, ActActICMARegularAndIrregularPeriods) {
    // 1. Regular semiannual period: 2024-01-15 to 2024-07-15 (182 days)
    DayCountContext semi_ctx;
    semi_ctx.ref_start = Date::parse_iso("2024-01-15");
    semi_ctx.ref_end = Date::parse_iso("2024-07-15");
    semi_ctx.frequency = CouponFrequency::Semiannual;

    EXPECT_EQ(year_fraction(*semi_ctx.ref_start, *semi_ctx.ref_end,
                            DayCountConvention::ActActICMA, semi_ctx),
              Decimal::from_string("0.5"));

    // Sub-period accrued interest: 2024-01-15 to 2024-04-15 (91 days out of 182)
    expect_near_boost(year_fraction(*semi_ctx.ref_start, Date::parse_iso("2024-04-15"),
                                    DayCountConvention::ActActICMA, semi_ctx),
                      cpp_dec_float_50(91) / (cpp_dec_float_50(2) * cpp_dec_float_50(182)));

    // 2. Irregular short front stub (semiannual bond, stub 2024-03-01 to 2024-07-01):
    // Notional quasi-period backward from 2024-07-01 is [2024-01-01, 2024-07-01] (182 days).
    DayCountContext short_stub_ctx;
    short_stub_ctx.ref_start = Date::parse_iso("2024-03-01");
    short_stub_ctx.ref_end = Date::parse_iso("2024-07-01");
    short_stub_ctx.frequency = CouponFrequency::Semiannual;

    expect_near_boost(year_fraction(*short_stub_ctx.ref_start, *short_stub_ctx.ref_end,
                                    DayCountConvention::ActActICMA, short_stub_ctx),
                      cpp_dec_float_50(122) / (cpp_dec_float_50(2) * cpp_dec_float_50(182)));

    // 3. Irregular long front stub (semiannual bond, stub 2024-01-01 to 2024-09-01):
    // Quasi-periods backward from 2024-09-01:
    //   [2024-03-01, 2024-09-01] (184 days, full overlap 184)
    //   [2023-09-01, 2024-03-01] (182 days, overlap 2024-01-01..2024-03-01 = 60 days)
    DayCountContext long_stub_ctx;
    long_stub_ctx.ref_start = Date::parse_iso("2024-01-01");
    long_stub_ctx.ref_end = Date::parse_iso("2024-09-01");
    long_stub_ctx.frequency = CouponFrequency::Semiannual;

    const cpp_dec_float_50 expected_long =
        cpp_dec_float_50("0.5") +
        cpp_dec_float_50(60) / (cpp_dec_float_50(2) * cpp_dec_float_50(182));
    expect_near_boost(year_fraction(*long_stub_ctx.ref_start, *long_stub_ctx.ref_end,
                                    DayCountConvention::ActActICMA, long_stub_ctx),
                      expected_long);

    // 4. Irregular long back stub (semiannual bond, stub 2024-01-01 to 2024-09-01, forward from ref_start):
    // Quasi-periods forward from 2024-01-01:
    //   [2024-01-01, 2024-07-01] (182 days, full overlap 182 -> 0.5)
    //   [2024-07-01, 2025-01-01] (184 days, overlap 2024-07-01..2024-09-01 = 62 days)
    DayCountContext back_stub_ctx = long_stub_ctx;
    back_stub_ctx.is_back_stub = true;
    const cpp_dec_float_50 expected_back =
        cpp_dec_float_50("0.5") +
        cpp_dec_float_50(62) / (cpp_dec_float_50(2) * cpp_dec_float_50(184));
    expect_near_boost(year_fraction(*back_stub_ctx.ref_start, *back_stub_ctx.ref_end,
                                    DayCountConvention::ActActICMA, back_stub_ctx),
                      expected_back);

    // 5. End-of-month Feb 29 -> Aug 31 regular period
    DayCountContext eom_ctx;
    eom_ctx.ref_start = Date::parse_iso("2024-02-29");
    eom_ctx.ref_end = Date::parse_iso("2024-08-31");
    eom_ctx.frequency = CouponFrequency::Semiannual;
    eom_ctx.end_of_month = true;
    EXPECT_EQ(year_fraction(*eom_ctx.ref_start, *eom_ctx.ref_end,
                            DayCountConvention::ActActICMA, eom_ctx),
              Decimal::from_string("0.5"));

    // 6. Negative interval antisymmetry
    EXPECT_EQ(year_fraction(*semi_ctx.ref_end, *semi_ctx.ref_start,
                            DayCountConvention::ActActICMA, semi_ctx),
              Decimal::from_string("-0.5"));
}

TEST(DayCountTest, InvalidContextAndNamesRejected) {
    const Date d1 = Date::parse_iso("2024-01-01");
    const Date d2 = Date::parse_iso("2024-07-01");

    // Missing frequency or ref dates for ICMA
    EXPECT_THROW((void)year_fraction(d1, d2, DayCountConvention::ActActICMA, {}),
                 InvalidDayCountContextError);

    DayCountContext missing_refs;
    missing_refs.frequency = CouponFrequency::Semiannual;
    EXPECT_THROW((void)year_fraction(d1, d2, DayCountConvention::ActActICMA, missing_refs),
                 InvalidDayCountContextError);

    // ref_start >= ref_end rejected even when start == end
    DayCountContext bad_refs;
    bad_refs.frequency = CouponFrequency::Semiannual;
    bad_refs.ref_start = d2;
    bad_refs.ref_end = d1;
    EXPECT_THROW((void)year_fraction(d1, d1, DayCountConvention::ActActICMA, bad_refs),
                 InvalidDayCountContextError);

    // String round-trip and invalid convention name
    EXPECT_EQ(parse_day_count_convention(to_string(DayCountConvention::ActActICMA)),
              DayCountConvention::ActActICMA);
    EXPECT_EQ(parse_day_count_convention(to_string(DayCountConvention::Thirty360US)),
              DayCountConvention::Thirty360US);
    EXPECT_THROW((void)parse_day_count_convention("INVALID/CONV"),
                 InvalidDayCountContextError);
}

}  // namespace

