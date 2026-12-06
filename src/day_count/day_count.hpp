#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "day_count/date.hpp"
#include "pricing/decimal.hpp"

namespace yubi::day_count {

enum class DayCountConvention {
    ActActICMA,   ///< Actual/Actual (ICMA Rule 251)
    ActActISDA,   ///< Actual/Actual (ISDA)
    Act360,       ///< Actual/360
    Act365F,      ///< Actual/365 Fixed
    Thirty360US   ///< 30/360 (US Bond Basis)
};

enum class CouponFrequency {
    Zero = 0,
    Annual = 1,
    Semiannual = 2,
    Quarterly = 4,
    Monthly = 12
};

/// Optional schedule context required by period-dependent conventions (e.g., ACT/ACT ICMA).
struct DayCountContext {
    std::optional<Date> ref_start{};
    std::optional<Date> ref_end{};
    std::optional<CouponFrequency> frequency{};
    bool end_of_month{false};    ///< Preserve end-of-month when stepping quasi-coupon periods
    bool thirty_360_eom{false};  ///< Apply US Bond Basis February EOM rule for 30/360
    bool is_back_stub{false};    ///< Anchor ICMA quasi-periods forward from ref_start
};

class InvalidDayCountContextError : public std::invalid_argument {
public:
    using std::invalid_argument::invalid_argument;
};

[[nodiscard]] std::string_view to_string(DayCountConvention convention) noexcept;
[[nodiscard]] DayCountConvention parse_day_count_convention(std::string_view name);

/// Computes the convention-specific day count between `start` and `end`.
/// Negative intervals (end < start) return -day_count(end, start, ...).
[[nodiscard]] int64_t day_count(const Date& start,
                                const Date& end,
                                DayCountConvention convention,
                                const DayCountContext& ctx = {});

/// Computes the year fraction alpha(start, end) under the requested day-count convention.
/// Negative intervals (end < start) are antisymmetric: -year_fraction(end, start, ...).
[[nodiscard]] yubi::pricing::Decimal year_fraction(
    const Date& start,
    const Date& end,
    DayCountConvention convention,
    const DayCountContext& ctx = {},
    yubi::pricing::RoundingMode mode = yubi::pricing::RoundingMode::HalfEven);

}  // namespace yubi::day_count

