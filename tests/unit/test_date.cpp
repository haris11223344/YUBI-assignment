#include <gtest/gtest.h>

#include "day_count/date.hpp"

namespace {

using yubi::day_count::Date;
using yubi::day_count::days_between;
using yubi::day_count::InvalidDateError;

TEST(DateTest, LeapYearRules) {
    EXPECT_TRUE(Date::is_leap_year(2000));
    EXPECT_TRUE(Date::is_leap_year(2024));
    EXPECT_FALSE(Date::is_leap_year(1900));
    EXPECT_FALSE(Date::is_leap_year(2100));
    EXPECT_FALSE(Date::is_leap_year(2023));

    EXPECT_EQ(Date::days_in_year(2024), 366);
    EXPECT_EQ(Date::days_in_year(2023), 365);
    EXPECT_EQ(Date::days_in_month(2024, 2), 29);
    EXPECT_EQ(Date::days_in_month(2023, 2), 28);
    EXPECT_EQ(Date::days_in_month(1900, 2), 28);
}

TEST(DateTest, ParseAndValidateDates) {
    const Date leap = Date::parse_iso("2024-02-29");
    EXPECT_EQ(leap.year(), 2024);
    EXPECT_EQ(leap.month(), 2);
    EXPECT_EQ(leap.day(), 29);
    EXPECT_TRUE(leap.is_end_of_month());
    EXPECT_EQ(leap.to_iso_string(), "2024-02-29");

    EXPECT_THROW((void)Date::from_ymd(2023, 2, 29), InvalidDateError);
    EXPECT_THROW((void)Date::from_ymd(1900, 2, 29), InvalidDateError);
    EXPECT_THROW((void)Date::from_ymd(2024, 0, 10), InvalidDateError);
    EXPECT_THROW((void)Date::from_ymd(2024, 13, 1), InvalidDateError);
    EXPECT_THROW((void)Date::from_ymd(2024, 4, 31), InvalidDateError);
    EXPECT_THROW((void)Date::from_ymd(0, 1, 1), InvalidDateError);
    EXPECT_THROW((void)Date::from_ymd(10000, 1, 1), InvalidDateError);

    EXPECT_THROW((void)Date::parse_iso(""), InvalidDateError);
    EXPECT_THROW((void)Date::parse_iso("2024/02/29"), InvalidDateError);
    EXPECT_THROW((void)Date::parse_iso("2024-2-29"), InvalidDateError);
    EXPECT_THROW((void)Date::parse_iso("2024-02-29 "), InvalidDateError);
}

TEST(DateTest, SerialDaysAndDayDifferences) {
    const Date epoch = Date::from_ymd(1970, 1, 1);
    EXPECT_EQ(epoch.serial_days(), 0);
    EXPECT_EQ(Date::from_serial_days(0), epoch);

    const Date d1 = Date::parse_iso("2024-01-01");
    const Date d2 = Date::parse_iso("2025-01-01");
    EXPECT_EQ(days_between(d1, d2), 366);
    EXPECT_EQ(days_between(d2, d1), -366);
    EXPECT_EQ(days_between(d1, d1), 0);

    // Round-trip boundary years
    const Date min_d = Date::from_ymd(1, 1, 1);
    const Date max_d = Date::from_ymd(9999, 12, 31);
    EXPECT_EQ(Date::from_serial_days(min_d.serial_days()), min_d);
    EXPECT_EQ(Date::from_serial_days(max_d.serial_days()), max_d);
    EXPECT_EQ(min_d.add_days(1), Date::from_ymd(1, 1, 2));
}

TEST(DateTest, MonthAdditionAndEndOfMonthRules) {
    const Date feb29 = Date::parse_iso("2024-02-29");
    EXPECT_EQ(feb29.add_months(6, true), Date::parse_iso("2024-08-31"));
    EXPECT_EQ(feb29.add_months(6, false), Date::parse_iso("2024-08-29"));
    EXPECT_EQ(feb29.add_months(12, true), Date::parse_iso("2025-02-28"));
    EXPECT_EQ(feb29.add_months(-6, true), Date::parse_iso("2023-08-31"));
    EXPECT_EQ(feb29.add_months(-14, false), Date::parse_iso("2022-12-29"));

    const Date jan31 = Date::parse_iso("2024-01-31");
    EXPECT_EQ(jan31.add_months(1, false), Date::parse_iso("2024-02-29"));
    EXPECT_EQ(jan31.add_months(1, true), Date::parse_iso("2024-02-29"));
    EXPECT_EQ(jan31.add_months(-2, false), Date::parse_iso("2023-11-30"));
}

}  // namespace

