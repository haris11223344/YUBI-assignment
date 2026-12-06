#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "day_count/calendar.hpp"
#include "day_count/date.hpp"
#include "pricing/bond_instrument.hpp"
#include "pricing/decimal.hpp"

namespace yubi::risk {

enum class ObservationSource {
    HistoricalObserved,
    Simulated
};

class InvalidRiskInputError : public std::invalid_argument {
public:
    using std::invalid_argument::invalid_argument;
};

[[nodiscard]] std::string_view to_string(ObservationSource source) noexcept;
[[nodiscard]] ObservationSource parse_observation_source(std::string_view name);

struct ScenarioPoint {
    yubi::pricing::Decimal rate_shift_bps;
    yubi::pricing::Decimal applied_rate;
    yubi::pricing::Decimal clean_price;
    yubi::pricing::Decimal dirty_price;
    yubi::pricing::Decimal clean_price_delta;
    yubi::pricing::Decimal dirty_price_delta;
    yubi::pricing::Decimal macaulay_duration;
    yubi::pricing::Decimal modified_duration;
    yubi::pricing::Decimal convexity;
    yubi::pricing::Decimal dv01;
};

struct ScenarioReport {
    std::string bond_id;
    yubi::day_count::Date pricing_date;
    yubi::pricing::Decimal base_rate;
    yubi::pricing::Decimal base_clean_price;
    yubi::pricing::Decimal base_dirty_price;
    std::vector<ScenarioPoint> scenarios;
};

struct DemandObservation {
    std::string observation_id;
    yubi::pricing::Decimal price;
    yubi::pricing::Decimal quantity;
    ObservationSource source{ObservationSource::HistoricalObserved};
};

struct ArcElasticitySegment {
    yubi::pricing::Decimal price_1;
    yubi::pricing::Decimal quantity_1;
    yubi::pricing::Decimal price_2;
    yubi::pricing::Decimal quantity_2;
    yubi::pricing::Decimal arc_elasticity;
};

struct ElasticityReport {
    ObservationSource source_type{ObservationSource::HistoricalObserved};
    std::size_t observation_count{0};
    yubi::pricing::Decimal log_log_elasticity;
    yubi::pricing::Decimal log_intercept;
    yubi::pricing::Decimal r_squared;
    std::vector<ArcElasticitySegment> arc_segments;
    std::string methodology_note;
};

class RiskAnalytics {
public:
    /// Evaluates bond price and sensitivities under multiple parallel rate shifts (in bps).
    [[nodiscard]] static ScenarioReport compute_scenarios(
        const yubi::pricing::BondInstrument& bond,
        const yubi::day_count::Date& pricing_date,
        const yubi::pricing::Decimal& base_rate,
        const std::vector<yubi::pricing::Decimal>& rate_shifts_bps,
        const yubi::day_count::HolidayCalendar& calendar =
            yubi::day_count::HolidayCalendar::weekends_only(),
        yubi::pricing::RoundingMode mode = yubi::pricing::RoundingMode::HalfEven);

    /// Estimates price elasticity of demand using log-log OLS and midpoint arc elasticity.
    /// Rejects mixed HistoricalObserved / Simulated inputs or non-positive observations.
    [[nodiscard]] static ElasticityReport estimate_demand_elasticity(
        const std::vector<DemandObservation>& observations,
        yubi::pricing::RoundingMode mode = yubi::pricing::RoundingMode::HalfEven);
};

}  // namespace yubi::risk

