#include <gtest/gtest.h>

#include "day_count/calendar.hpp"

namespace {

using yubi::day_count::BusinessDayConvention;
using yubi::day_count::Date;
using yubi::day_count::day_of_week;
using yubi::day_count::HolidayCalendar;
using yubi::day_count::InvalidCalendarError;
using yubi::day_count::is_weekend;
using yubi::day_count::parse_business_day_convention;
using yubi::day_count::to_string;
using yubi::day_count::Weekday;

TEST(CalendarTest, WeekdaysAndWeekends) {
    EXPECT_EQ(day_of_week(Date::parse_iso("1970-01-01")), Weekday::Thursday);
    EXPECT_EQ(day_of_week(Date::parse_iso("2024-08-30")), Weekday::Friday);
    EXPECT_EQ(day_of_week(Date::parse_iso("2024-08-31")), Weekday::Saturday);
    EXPECT_EQ(day_of_week(Date::parse_iso("2024-09-01")), Weekday::Sunday);
    EXPECT_EQ(day_of_week(Date::parse_iso("2024-09-02")), Weekday::Monday);

    EXPECT_FALSE(is_weekend(Date::parse_iso("2024-08-30")));
    EXPECT_TRUE(is_weekend(Date::parse_iso("2024-08-31")));
    EXPECT_TRUE(is_weekend(Date::parse_iso("2024-09-01")));
    EXPECT_FALSE(is_weekend(Date::parse_iso("2024-09-02")));
}

TEST(CalendarTest, BusinessDayConventionsAndMonthBoundary) {
    const HolidayCalendar cal = HolidayCalendar::weekends_only();

    // 2024-08-31 is Saturday: Following crosses into September; ModifiedFollowing stays in August.
    const Date sat_eom = Date::parse_iso("2024-08-31");
    EXPECT_EQ(cal.adjust(sat_eom, BusinessDayConvention::Unadjusted), sat_eom);
    EXPECT_EQ(cal.adjust(sat_eom, BusinessDayConvention::Following),
              Date::parse_iso("2024-09-02"));
    EXPECT_EQ(cal.adjust(sat_eom, BusinessDayConvention::ModifiedFollowing),
              Date::parse_iso("2024-08-30"));
    EXPECT_EQ(cal.adjust(sat_eom, BusinessDayConvention::Preceding),
              Date::parse_iso("2024-08-30"));

    // 2024-09-01 is Sunday: Preceding crosses into August; ModifiedPreceding stays in September.
    const Date sun_bom = Date::parse_iso("2024-09-01");
    EXPECT_EQ(cal.adjust(sun_bom, BusinessDayConvention::Preceding),
              Date::parse_iso("2024-08-30"));
    EXPECT_EQ(cal.adjust(sun_bom, BusinessDayConvention::ModifiedPreceding),
              Date::parse_iso("2024-09-02"));
}

TEST(CalendarTest, ExplicitAndSampleHolidays) {
    const HolidayCalendar us_cal = HolidayCalendar::us_nyse_sample(2020, 2030);
    // 2024-07-04 is Thursday -> US Independence Day holiday
    const Date july4 = Date::parse_iso("2024-07-04");
    EXPECT_TRUE(us_cal.is_holiday(july4));
    EXPECT_FALSE(us_cal.is_business_day(july4));
    EXPECT_EQ(us_cal.adjust(july4, BusinessDayConvention::Following),
              Date::parse_iso("2024-07-05"));

    // 2023-01-01 is Sunday -> observed Monday 2023-01-02
    EXPECT_TRUE(us_cal.is_holiday(Date::parse_iso("2023-01-02")));
    EXPECT_EQ(us_cal.adjust(Date::parse_iso("2023-01-01"), BusinessDayConvention::Following),
              Date::parse_iso("2023-01-03"));

    EXPECT_EQ(parse_business_day_convention(to_string(BusinessDayConvention::ModifiedFollowing)),
              BusinessDayConvention::ModifiedFollowing);
    EXPECT_THROW((void)HolidayCalendar("", {}), InvalidCalendarError);
    EXPECT_THROW((void)parse_business_day_convention("BAD_BDC"), InvalidCalendarError);
}

}  // namespace

