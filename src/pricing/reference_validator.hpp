#pragma once

#include <string>

#include "day_count/calendar.hpp"
#include "day_count/date.hpp"
#include "pricing/bond_instrument.hpp"
#include "pricing/bond_pricer.hpp"
#include "pricing/decimal.hpp"

namespace yubi::pricing {

struct ReferenceComparison {
    bool within_tolerance{false};
    std::string ref_dirty_price;
    std::string ref_clean_price;
    std::string ref_accrued_interest;
    std::string ref_macaulay_duration;
    std::string ref_modified_duration;
    std::string ref_convexity;
    std::string max_relative_error;
};

/// Independent 50-digit Boost.Multiprecision reference pricing validator.
class ReferenceValidator {
public:
    /// Independently prices `bond` at `discount_rate` using cpp_dec_float_50
    /// and compares dirty/clean/accrued/duration/convexity against `result`.
    [[nodiscard]] static ReferenceComparison verify_against_boost(
        const BondInstrument& bond,
        const yubi::day_count::Date& pricing_date,
        const Decimal& discount_rate,
        const BondPricingResult& result,
        const Decimal& max_rel_tolerance = Decimal::from_string("0.00000001"),  // 1e-8
        const yubi::day_count::HolidayCalendar& calendar =
            yubi::day_count::HolidayCalendar::weekends_only());
};

}  // namespace yubi::pricing

