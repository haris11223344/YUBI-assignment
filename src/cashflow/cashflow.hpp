#pragma once

#include <cstddef>
#include <stdexcept>
#include <vector>

#include "day_count/calendar.hpp"
#include "day_count/date.hpp"
#include "pricing/bond_instrument.hpp"
#include "pricing/decimal.hpp"

namespace yubi::cashflow {

class InvalidScheduleError : public std::invalid_argument {
public:
    using std::invalid_argument::invalid_argument;
};

/// Single scheduled cash-flow period for a bond instrument.
struct CashFlowPeriod {
    std::size_t period_index{0};  ///< 1-based coupon/cash-flow index
    yubi::day_count::Date accrual_start;
    yubi::day_count::Date accrual_end;
    yubi::day_count::Date payment_date;
    bool is_irregular{false};
    bool is_back_stub{false};
    yubi::pricing::Decimal year_fraction;
    yubi::pricing::Decimal coupon_amount;
    yubi::pricing::Decimal principal_amount;
    yubi::pricing::Decimal total_amount;
};

/// Generates deterministic cash-flow schedules from bond terms and holiday calendars.
class CashFlowGenerator {
public:
    /// Generates the complete cash-flow schedule from issue_date to maturity_date.
    /// Validates term-sheet invariants and guarantees strictly increasing payment dates.
    [[nodiscard]] static std::vector<CashFlowPeriod> generate(
        const yubi::pricing::BondInstrument& bond,
        const yubi::day_count::HolidayCalendar& calendar =
            yubi::day_count::HolidayCalendar::weekends_only(),
        yubi::pricing::RoundingMode rounding = yubi::pricing::RoundingMode::HalfEven);
};

}  // namespace yubi::cashflow

