#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "cashflow/cashflow.hpp"
#include "day_count/calendar.hpp"
#include "day_count/date.hpp"
#include "market_data/market_data.hpp"
#include "pricing/bond_instrument.hpp"
#include "pricing/decimal.hpp"

namespace yubi::pricing {

inline constexpr std::string_view kEngineVersion = "1.0.0";

class PricingError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class YtmConvergenceError : public PricingError {
public:
    using PricingError::PricingError;
};

struct PricedCashFlow {
    yubi::cashflow::CashFlowPeriod period;
    Decimal time_years;
    Decimal discount_factor;
    Decimal present_value;
};

struct BondPricingResult {
    std::string bond_id;
    yubi::day_count::Date pricing_date;
    std::string snapshot_id;
    uint64_t snapshot_version{0};
    std::string engine_version;
    Decimal clean_price;
    Decimal dirty_price;
    Decimal accrued_interest;
    Decimal ytm;
    Decimal total_future_cashflows;
    Decimal macaulay_duration;
    Decimal modified_duration;
    Decimal convexity;
    Decimal dv01;
    std::vector<PricedCashFlow> cash_flows;
    std::string conventions_summary;
};

/// Deterministic bond pricing engine: DCF valuation, accrued interest, YTM, and risk sensitivities.
class BondPricer {
public:
    /// Computes accrued interest at `pricing_date` for an existing schedule.
    [[nodiscard]] static Decimal accrued_interest(
        const BondInstrument& bond,
        const yubi::day_count::Date& pricing_date,
        const std::vector<yubi::cashflow::CashFlowPeriod>& schedule,
        RoundingMode mode = RoundingMode::HalfEven);

    /// Solves yield-to-maturity given a target dirty price via safeguarded Newton-Raphson + bisection.
    [[nodiscard]] static Decimal calculate_ytm(
        const BondInstrument& bond,
        const yubi::day_count::Date& pricing_date,
        const Decimal& target_dirty_price,
        const std::vector<yubi::cashflow::CashFlowPeriod>& schedule,
        RoundingMode mode = RoundingMode::HalfEven);

    /// Prices a bond using a flat market discount rate under the bond's compounding convention.
    [[nodiscard]] static BondPricingResult price_with_rate(
        const BondInstrument& bond,
        const yubi::day_count::Date& pricing_date,
        const Decimal& discount_rate,
        const std::string& snapshot_id = "DIRECT_RATE",
        uint64_t snapshot_version = 1,
        const yubi::day_count::HolidayCalendar& calendar =
            yubi::day_count::HolidayCalendar::weekends_only(),
        RoundingMode mode = RoundingMode::HalfEven);

    /// Prices a bond against an immutable MarketDataSnapshot (either a named rate or yield curve).
    [[nodiscard]] static BondPricingResult price_with_snapshot(
        const BondInstrument& bond,
        const yubi::day_count::Date& pricing_date,
        const std::shared_ptr<const yubi::market_data::MarketDataSnapshot>& snapshot,
        const std::string& rate_or_curve_id,
        bool use_curve = false,
        std::optional<int64_t> evaluation_epoch_seconds = std::nullopt,
        const yubi::day_count::HolidayCalendar& calendar =
            yubi::day_count::HolidayCalendar::weekends_only(),
        RoundingMode mode = RoundingMode::HalfEven);
};

}  // namespace yubi::pricing

