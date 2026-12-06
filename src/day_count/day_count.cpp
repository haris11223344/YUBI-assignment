#include "day_count/day_count.hpp"

#include <algorithm>

namespace yubi::day_count {

namespace {

using yubi::pricing::Decimal;
using yubi::pricing::RoundingMode;

int frequency_to_int(CouponFrequency freq) {
    switch (freq) {
        case CouponFrequency::Zero:
            throw InvalidDayCountContextError(
                "ACT/ACT (ICMA) requires a positive coupon frequency (Annual/Semiannual/Quarterly/Monthly)");
        case CouponFrequency::Annual:
            return 1;
        case CouponFrequency::Semiannual:
            return 2;
        case CouponFrequency::Quarterly:
            return 4;
        case CouponFrequency::Monthly:
            return 12;
    }
    throw InvalidDayCountContextError("Unsupported coupon frequency");
}

int64_t thirty_360_us_days(const Date& start, const Date& end, bool eom_rule) {
    if (start == end) {
        return 0;
    }
    if (end < start) {
        return -thirty_360_us_days(end, start, eom_rule);
    }

    const int y1 = start.year();
    const int m1 = start.month();
    int d1 = start.day();

    const int y2 = end.year();
    const int m2 = end.month();
    int d2 = end.day();

    if (eom_rule) {
        const bool start_is_feb_eom = (m1 == 2) && start.is_end_of_month();
        const bool end_is_feb_eom = (m2 == 2) && end.is_end_of_month();
        if (start_is_feb_eom && end_is_feb_eom) {
            d2 = 30;
        }
        if (start_is_feb_eom) {
            d1 = 30;
        }
    }

    if (d1 == 31) {
        d1 = 30;
    }
    if (d2 == 31 && d1 == 30) {
        d2 = 30;
    }

    return static_cast<int64_t>(y2 - y1) * 360 +
           static_cast<int64_t>(m2 - m1) * 30 +
           static_cast<int64_t>(d2 - d1);
}

Decimal act_act_isda_yf(const Date& start, const Date& end, RoundingMode mode) {
    if (start.year() == end.year()) {
        return Decimal::from_int(days_between(start, end))
            .div_int(Date::days_in_year(start.year()), mode);
    }

    Decimal total = Decimal::zero();
    for (int year = start.year(); year <= end.year(); ++year) {
        const Date year_start = (year == start.year()) ? start : Date::from_ymd(year, 1, 1);
        const Date year_end =
            (year == end.year()) ? end : Date::from_ymd(year + 1, 1, 1);
        const int64_t days_in_slice = days_between(year_start, year_end);
        if (days_in_slice > 0) {
            if (year > start.year() && year < end.year()) {
                total += Decimal::one();
            } else {
                total += Decimal::from_int(days_in_slice)
                             .div_int(Date::days_in_year(year), mode);
            }
        }
    }
    return total;
}

Decimal act_act_icma_yf(const Date& start,
                        const Date& end,
                        const DayCountContext& ctx,
                        RoundingMode mode) {
    if (!ctx.frequency.has_value()) {
        throw InvalidDayCountContextError(
            "ACT/ACT (ICMA) requires DayCountContext::frequency");
    }
    if (!ctx.ref_start.has_value() || !ctx.ref_end.has_value()) {
        throw InvalidDayCountContextError(
            "ACT/ACT (ICMA) requires DayCountContext::ref_start and ref_end");
    }
    if (*ctx.ref_start >= *ctx.ref_end) {
        throw InvalidDayCountContextError(
            "ACT/ACT (ICMA) requires ref_start < ref_end");
    }

    const int freq = frequency_to_int(*ctx.frequency);
    const int months_step = 12 / freq;
    const bool eom = ctx.end_of_month;

    // Fast exact path for a single regular period or sub-period within it.
    if ((ctx.ref_start->add_months(months_step, eom) == *ctx.ref_end ||
         ctx.ref_end->add_months(-months_step, eom) == *ctx.ref_start) &&
        start >= *ctx.ref_start && end <= *ctx.ref_end) {
        const int64_t num_days = days_between(start, end);
        const int64_t denom_days = days_between(*ctx.ref_start, *ctx.ref_end);
        return Decimal::from_int(num_days).div_int(static_cast<int64_t>(freq) * denom_days,
                                                   mode);
    }

    // General ICMA Rule 251 quasi-coupon decomposition for irregular stubs and multi-period spans.
    Decimal total = Decimal::zero();
    if (!ctx.is_back_stub) {
        const Date anchor = *ctx.ref_end;
        auto q_date = [&](int64_t idx) {
            return anchor.add_months(idx * months_step, eom);
        };

        int64_t idx_end = 0;
        if (end <= anchor) {
            while (q_date(idx_end - 1) >= end) {
                --idx_end;
            }
        } else {
            while (q_date(idx_end) < end) {
                ++idx_end;
            }
        }

        int64_t idx = idx_end;
        while (q_date(idx) > start) {
            const Date q_hi = q_date(idx);
            const Date q_lo = q_date(idx - 1);
            const Date sub_start = std::max(start, q_lo);
            const Date sub_end = std::min(end, q_hi);
            if (sub_start < sub_end) {
                const int64_t sub_days = days_between(sub_start, sub_end);
                const int64_t q_days = days_between(q_lo, q_hi);
                total += Decimal::from_int(sub_days)
                             .div_int(static_cast<int64_t>(freq) * q_days, mode);
            }
            --idx;
        }
    } else {
        const Date anchor = *ctx.ref_start;
        auto q_date = [&](int64_t idx) {
            return anchor.add_months(idx * months_step, eom);
        };

        int64_t idx_start = 0;
        if (start >= anchor) {
            while (q_date(idx_start + 1) <= start) {
                ++idx_start;
            }
        } else {
            while (q_date(idx_start) > start) {
                --idx_start;
            }
        }

        int64_t idx = idx_start;
        while (q_date(idx) < end) {
            const Date q_lo = q_date(idx);
            const Date q_hi = q_date(idx + 1);
            const Date sub_start = std::max(start, q_lo);
            const Date sub_end = std::min(end, q_hi);
            if (sub_start < sub_end) {
                const int64_t sub_days = days_between(sub_start, sub_end);
                const int64_t q_days = days_between(q_lo, q_hi);
                total += Decimal::from_int(sub_days)
                             .div_int(static_cast<int64_t>(freq) * q_days, mode);
            }
            ++idx;
        }
    }

    return total;
}

}  // namespace

std::string_view to_string(DayCountConvention convention) noexcept {
    switch (convention) {
        case DayCountConvention::ActActICMA:
            return "ACT/ACT (ICMA)";
        case DayCountConvention::ActActISDA:
            return "ACT/ACT (ISDA)";
        case DayCountConvention::Act360:
            return "ACT/360";
        case DayCountConvention::Act365F:
            return "ACT/365F";
        case DayCountConvention::Thirty360US:
            return "30/360";
    }
    return "UNKNOWN";
}

DayCountConvention parse_day_count_convention(std::string_view name) {
    if (name == "ACT/ACT (ICMA)" || name == "ACT/ACT_ICMA" || name == "ACT/ACT") {
        return DayCountConvention::ActActICMA;
    }
    if (name == "ACT/ACT (ISDA)" || name == "ACT/ACT_ISDA") {
        return DayCountConvention::ActActISDA;
    }
    if (name == "ACT/360") {
        return DayCountConvention::Act360;
    }
    if (name == "ACT/365F" || name == "ACT/365") {
        return DayCountConvention::Act365F;
    }
    if (name == "30/360" || name == "30/360 US" || name == "30U/360") {
        return DayCountConvention::Thirty360US;
    }
    throw InvalidDayCountContextError("Unsupported day-count convention");
}

int64_t day_count(const Date& start,
                  const Date& end,
                  DayCountConvention convention,
                  const DayCountContext& ctx) {
    switch (convention) {
        case DayCountConvention::ActActICMA:
        case DayCountConvention::ActActISDA:
        case DayCountConvention::Act360:
        case DayCountConvention::Act365F:
            return days_between(start, end);
        case DayCountConvention::Thirty360US:
            return thirty_360_us_days(start, end, ctx.thirty_360_eom);
    }
    throw InvalidDayCountContextError("Unsupported day-count convention");
}

Decimal year_fraction(const Date& start,
                      const Date& end,
                      DayCountConvention convention,
                      const DayCountContext& ctx,
                      RoundingMode mode) {
    if (convention == DayCountConvention::ActActICMA) {
        // Validate context even when start == end so invalid ICMA configs fail fast.
        if (!ctx.frequency.has_value()) {
            throw InvalidDayCountContextError(
                "ACT/ACT (ICMA) requires DayCountContext::frequency");
        }
        (void)frequency_to_int(*ctx.frequency);
        if (!ctx.ref_start.has_value() || !ctx.ref_end.has_value()) {
            throw InvalidDayCountContextError(
                "ACT/ACT (ICMA) requires DayCountContext::ref_start and ref_end");
        }
        if (*ctx.ref_start >= *ctx.ref_end) {
            throw InvalidDayCountContextError(
                "ACT/ACT (ICMA) requires ref_start < ref_end");
        }
    }

    if (start == end) {
        return Decimal::zero();
    }
    if (end < start) {
        return year_fraction(end, start, convention, ctx, mode).negate();
    }

    switch (convention) {
        case DayCountConvention::ActActICMA:
            return act_act_icma_yf(start, end, ctx, mode);
        case DayCountConvention::ActActISDA:
            return act_act_isda_yf(start, end, mode);
        case DayCountConvention::Act360:
            return Decimal::from_int(days_between(start, end)).div_int(360, mode);
        case DayCountConvention::Act365F:
            return Decimal::from_int(days_between(start, end)).div_int(365, mode);
        case DayCountConvention::Thirty360US:
            return Decimal::from_int(thirty_360_us_days(start, end, ctx.thirty_360_eom))
                .div_int(360, mode);
    }
    throw InvalidDayCountContextError("Unsupported day-count convention");
}

}  // namespace yubi::day_count

