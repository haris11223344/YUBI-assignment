#include "day_count/calendar.hpp"

#include <algorithm>

namespace yubi::day_count {

Weekday day_of_week(const Date& date) noexcept {
    const int64_t s = date.serial_days();
    const int64_t w = ((s + 4) % 7 + 7) % 7;
    return static_cast<Weekday>(w);
}

bool is_weekend(const Date& date) noexcept {
    const Weekday w = day_of_week(date);
    return w == Weekday::Saturday || w == Weekday::Sunday;
}

std::string_view to_string(BusinessDayConvention bdc) noexcept {
    switch (bdc) {
        case BusinessDayConvention::Unadjusted:
            return "Unadjusted";
        case BusinessDayConvention::Following:
            return "Following";
        case BusinessDayConvention::ModifiedFollowing:
            return "ModifiedFollowing";
        case BusinessDayConvention::Preceding:
            return "Preceding";
        case BusinessDayConvention::ModifiedPreceding:
            return "ModifiedPreceding";
    }
    return "UNKNOWN";
}

BusinessDayConvention parse_business_day_convention(std::string_view name) {
    if (name == "Unadjusted" || name == "UNADJUSTED") {
        return BusinessDayConvention::Unadjusted;
    }
    if (name == "Following" || name == "FOLLOWING") {
        return BusinessDayConvention::Following;
    }
    if (name == "ModifiedFollowing" || name == "MODIFIED_FOLLOWING" ||
        name == "Modified Following") {
        return BusinessDayConvention::ModifiedFollowing;
    }
    if (name == "Preceding" || name == "PRECEDING") {
        return BusinessDayConvention::Preceding;
    }
    if (name == "ModifiedPreceding" || name == "MODIFIED_PRECEDING" ||
        name == "Modified Preceding") {
        return BusinessDayConvention::ModifiedPreceding;
    }
    throw InvalidCalendarError("Unsupported business-day convention");
}

HolidayCalendar::HolidayCalendar(std::string name, std::vector<Date> holidays)
    : name_(std::move(name)), holidays_(std::move(holidays)) {
    if (name_.empty()) {
        throw InvalidCalendarError("HolidayCalendar name cannot be empty");
    }
    std::sort(holidays_.begin(), holidays_.end());
    holidays_.erase(std::unique(holidays_.begin(), holidays_.end()), holidays_.end());
}

HolidayCalendar HolidayCalendar::weekends_only() {
    return HolidayCalendar{"WEEKENDS_ONLY", {}};
}

HolidayCalendar HolidayCalendar::us_nyse_sample(int start_year, int end_year) {
    if (start_year < Date::kMinYear || end_year > Date::kMaxYear || start_year > end_year) {
        throw InvalidCalendarError("Invalid year range for holiday calendar");
    }
    std::vector<Date> holidays;
    holidays.reserve(static_cast<std::size_t>(end_year - start_year + 1) * 4);
    auto add_observed = [&](const Date& d) {
        const Weekday w = day_of_week(d);
        if (w == Weekday::Saturday) {
            if (d.year() > Date::kMinYear || d.month() > 1 || d.day() > 1) {
                holidays.push_back(d.add_days(-1));
            }
        } else if (w == Weekday::Sunday) {
            if (d.year() < Date::kMaxYear || d.month() < 12 || d.day() < 31) {
                holidays.push_back(d.add_days(1));
            }
        } else {
            holidays.push_back(d);
        }
    };
    for (int y = start_year; y <= end_year; ++y) {
        add_observed(Date::from_ymd(y, 1, 1));    // New Year's Day
        add_observed(Date::from_ymd(y, 7, 4));    // Independence Day
        add_observed(Date::from_ymd(y, 12, 25));  // Christmas Day
    }
    return HolidayCalendar{"US_SAMPLE", std::move(holidays)};
}

bool HolidayCalendar::is_holiday(const Date& date) const noexcept {
    return std::binary_search(holidays_.begin(), holidays_.end(), date);
}

bool HolidayCalendar::is_business_day(const Date& date) const noexcept {
    return !is_weekend(date) && !is_holiday(date);
}

Date HolidayCalendar::adjust(const Date& date, BusinessDayConvention convention) const {
    if (convention == BusinessDayConvention::Unadjusted || is_business_day(date)) {
        return date;
    }

    auto step_forward = [&](Date d) {
        int guard = 0;
        while (!is_business_day(d)) {
            if (++guard > 366) {
                throw InvalidCalendarError("Exceeded maximum forward business-day search");
            }
            d = d.add_days(1);
        }
        return d;
    };

    auto step_backward = [&](Date d) {
        int guard = 0;
        while (!is_business_day(d)) {
            if (++guard > 366) {
                throw InvalidCalendarError("Exceeded maximum backward business-day search");
            }
            d = d.add_days(-1);
        }
        return d;
    };

    switch (convention) {
        case BusinessDayConvention::Unadjusted:
            return date;
        case BusinessDayConvention::Following:
            return step_forward(date);
        case BusinessDayConvention::Preceding:
            return step_backward(date);
        case BusinessDayConvention::ModifiedFollowing: {
            const Date candidate = step_forward(date);
            if (candidate.month() != date.month() || candidate.year() != date.year()) {
                return step_backward(date);
            }
            return candidate;
        }
        case BusinessDayConvention::ModifiedPreceding: {
            const Date candidate = step_backward(date);
            if (candidate.month() != date.month() || candidate.year() != date.year()) {
                return step_forward(date);
            }
            return candidate;
        }
    }
    throw InvalidCalendarError("Unsupported business-day convention");
}

}  // namespace yubi::day_count

