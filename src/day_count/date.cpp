#include "day_count/date.hpp"

#include <array>
#include <cstdio>

namespace yubi::day_count {

namespace {

constexpr std::array<int, 12> kDaysInCommonMonth = {
    31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31,
};

int parse_fixed_digits(std::string_view sv, std::size_t offset, std::size_t count) {
    int value = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const char ch = sv[offset + i];
        if (ch < '0' || ch > '9') {
            throw InvalidDateError("Invalid digit in ISO-8601 date string");
        }
        value = value * 10 + (ch - '0');
    }
    return value;
}

}  // namespace

int Date::days_in_month(int year, int month) {
    if (year < kMinYear || year > kMaxYear) {
        throw InvalidDateError("Year out of supported range [1, 9999]");
    }
    if (month < 1 || month > 12) {
        throw InvalidDateError("Month out of range [1, 12]");
    }
    if (month == 2 && is_leap_year(year)) {
        return 29;
    }
    return kDaysInCommonMonth[static_cast<std::size_t>(month - 1)];
}

Date Date::from_ymd(int year, int month, int day) {
    const int dim = days_in_month(year, month);
    if (day < 1 || day > dim) {
        throw InvalidDateError("Day out of range for given year and month");
    }
    return Date{year, month, day};
}

Date Date::parse_iso(std::string_view iso_date) {
    if (iso_date.size() != 10 || iso_date[4] != '-' || iso_date[7] != '-') {
        throw InvalidDateError("Date must match strict YYYY-MM-DD format");
    }
    const int year = parse_fixed_digits(iso_date, 0, 4);
    const int month = parse_fixed_digits(iso_date, 5, 2);
    const int day = parse_fixed_digits(iso_date, 8, 2);
    return from_ymd(year, month, day);
}

Date Date::from_serial_days(int64_t days_since_epoch) {
    // Howard Hinnant's civil_from_days algorithm (Gregorian proleptic calendar).
    const int64_t z = days_since_epoch + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t d = doy - (153 * mp + 2) / 5 + 1;
    const int64_t m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2) ? 1 : 0;

    if (y < kMinYear || y > kMaxYear) {
        throw InvalidDateError("Resulting date year out of supported range [1, 9999]");
    }
    return from_ymd(static_cast<int>(y), static_cast<int>(m), static_cast<int>(d));
}

bool Date::is_end_of_month() const noexcept {
    if (month_ == 2 && is_leap_year(year_)) {
        return day_ == 29;
    }
    return day_ == kDaysInCommonMonth[static_cast<std::size_t>(month_ - 1)];
}

int64_t Date::serial_days() const noexcept {
    // Howard Hinnant's days_from_civil algorithm (1970-01-01 == 0).
    int64_t y = year_;
    const int64_t m = month_;
    const int64_t d = day_;
    y -= (m <= 2) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

Date Date::add_days(int64_t days) const {
    return from_serial_days(serial_days() + days);
}

Date Date::add_months(int64_t months, bool preserve_end_of_month) const {
    const int64_t total_months =
        static_cast<int64_t>(year_) * 12 + static_cast<int64_t>(month_ - 1) + months;
    const int64_t new_year_64 =
        (total_months >= 0) ? (total_months / 12) : ((total_months - 11) / 12);
    const int new_month = static_cast<int>(total_months - new_year_64 * 12 + 1);

    if (new_year_64 < kMinYear || new_year_64 > kMaxYear) {
        throw InvalidDateError("Resulting date year out of supported range [1, 9999]");
    }
    const int new_year = static_cast<int>(new_year_64);
    const int max_day = days_in_month(new_year, new_month);
    const int new_day =
        (preserve_end_of_month && is_end_of_month()) ? max_day : std::min(day_, max_day);
    return Date{new_year, new_month, new_day};
}

std::string Date::to_iso_string() const {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", year_, month_, day_);
    return std::string(buf);
}

int64_t days_between(const Date& start, const Date& end) noexcept {
    return end.serial_days() - start.serial_days();
}

}  // namespace yubi::day_count

