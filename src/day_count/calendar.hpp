#pragma once

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "day_count/date.hpp"

namespace yubi::day_count {

enum class Weekday {
    Sunday = 0,
    Monday = 1,
    Tuesday = 2,
    Wednesday = 3,
    Thursday = 4,
    Friday = 5,
    Saturday = 6
};

enum class BusinessDayConvention {
    Unadjusted,
    Following,
    ModifiedFollowing,
    Preceding,
    ModifiedPreceding
};

class InvalidCalendarError : public std::invalid_argument {
public:
    using std::invalid_argument::invalid_argument;
};

[[nodiscard]] Weekday day_of_week(const Date& date) noexcept;
[[nodiscard]] bool is_weekend(const Date& date) noexcept;

[[nodiscard]] std::string_view to_string(BusinessDayConvention bdc) noexcept;
[[nodiscard]] BusinessDayConvention parse_business_day_convention(std::string_view name);

/// Immutable holiday calendar using sorted holiday dates and Saturday/Sunday weekends.
class HolidayCalendar {
public:
    HolidayCalendar() = default;
    HolidayCalendar(std::string name, std::vector<Date> holidays);

    /// Standard weekend-only calendar (Saturday and Sunday non-business days).
    [[nodiscard]] static HolidayCalendar weekends_only();

    /// Explicit US-style fixed-holiday sample calendar for deterministic evaluation.
    [[nodiscard]] static HolidayCalendar us_nyse_sample(int start_year = 2000,
                                                        int end_year = 2060);

    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    [[nodiscard]] const std::vector<Date>& holidays() const noexcept { return holidays_; }

    [[nodiscard]] bool is_holiday(const Date& date) const noexcept;
    [[nodiscard]] bool is_business_day(const Date& date) const noexcept;

    /// Adjusts `date` according to `convention` using this calendar.
    [[nodiscard]] Date adjust(const Date& date, BusinessDayConvention convention) const;

private:
    std::string name_{"WEEKENDS_ONLY"};
    std::vector<Date> holidays_{};
};

}  // namespace yubi::day_count

