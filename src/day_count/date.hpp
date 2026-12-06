#pragma once

#include <compare>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace yubi::day_count {

class InvalidDateError : public std::invalid_argument {
public:
    using std::invalid_argument::invalid_argument;
};

/// Immutable Gregorian calendar date with validated year [1, 9999].
class Date {
public:
    static constexpr int kMinYear = 1;
    static constexpr int kMaxYear = 9999;

    static Date from_ymd(int year, int month, int day);
    static Date parse_iso(std::string_view iso_date);
    static Date from_serial_days(int64_t days_since_epoch);

    [[nodiscard]] static constexpr bool is_leap_year(int year) noexcept {
        return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
    }

    [[nodiscard]] static int days_in_month(int year, int month);
    [[nodiscard]] static constexpr int days_in_year(int year) noexcept {
        return is_leap_year(year) ? 366 : 365;
    }

    [[nodiscard]] constexpr int year() const noexcept { return year_; }
    [[nodiscard]] constexpr int month() const noexcept { return month_; }
    [[nodiscard]] constexpr int day() const noexcept { return day_; }

    [[nodiscard]] bool is_end_of_month() const noexcept;
    [[nodiscard]] int64_t serial_days() const noexcept;

    [[nodiscard]] Date add_days(int64_t days) const;
    [[nodiscard]] Date add_months(int64_t months, bool preserve_end_of_month = false) const;

    [[nodiscard]] std::string to_iso_string() const;

    friend constexpr bool operator==(const Date& lhs, const Date& rhs) noexcept {
        return lhs.year_ == rhs.year_ && lhs.month_ == rhs.month_ && lhs.day_ == rhs.day_;
    }

    friend constexpr std::strong_ordering operator<=>(const Date& lhs,
                                                      const Date& rhs) noexcept {
        if (auto cmp = lhs.year_ <=> rhs.year_; cmp != 0) {
            return cmp;
        }
        if (auto cmp = lhs.month_ <=> rhs.month_; cmp != 0) {
            return cmp;
        }
        return lhs.day_ <=> rhs.day_;
    }

private:
    constexpr Date(int year, int month, int day) noexcept
        : year_(year), month_(month), day_(day) {}

    int year_{1970};
    int month_{1};
    int day_{1};
};

/// Signed calendar day difference (end - start).
[[nodiscard]] int64_t days_between(const Date& start, const Date& end) noexcept;

}  // namespace yubi::day_count

