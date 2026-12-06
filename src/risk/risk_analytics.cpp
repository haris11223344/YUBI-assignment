#include "risk/risk_analytics.hpp"

#include <algorithm>

#include "pricing/bond_pricer.hpp"
#include "pricing/decimal_math.hpp"

namespace yubi::risk {

namespace {

using yubi::day_count::Date;
using yubi::day_count::HolidayCalendar;
using yubi::pricing::BondInstrument;
using yubi::pricing::BondPricer;
using yubi::pricing::BondPricingResult;
using yubi::pricing::Decimal;
using yubi::pricing::decimal_ln;
using yubi::pricing::RoundingMode;

}  // namespace

std::string_view to_string(ObservationSource source) noexcept {
    switch (source) {
        case ObservationSource::HistoricalObserved:
            return "HistoricalObserved";
        case ObservationSource::Simulated:
            return "Simulated";
    }
    return "UNKNOWN";
}

ObservationSource parse_observation_source(std::string_view name) {
    if (name == "HistoricalObserved" || name == "HISTORICAL_OBSERVED" || name == "historical") {
        return ObservationSource::HistoricalObserved;
    }
    if (name == "Simulated" || name == "SIMULATED" || name == "simulated") {
        return ObservationSource::Simulated;
    }
    throw InvalidRiskInputError("Unsupported demand observation source type");
}

ScenarioReport RiskAnalytics::compute_scenarios(const BondInstrument& bond,
                                                const Date& pricing_date,
                                                const Decimal& base_rate,
                                                const std::vector<Decimal>& rate_shifts_bps,
                                                const HolidayCalendar& calendar,
                                                RoundingMode mode) {
    if (rate_shifts_bps.empty()) {
        throw InvalidRiskInputError("At least one scenario rate shift is required");
    }

    const BondPricingResult base = BondPricer::price_with_rate(
        bond, pricing_date, base_rate, "SCENARIO_BASE", 1, calendar, mode);

    const Decimal bps_divisor = Decimal::from_int(10000);
    std::vector<ScenarioPoint> points;
    points.reserve(rate_shifts_bps.size());

    for (const auto& shift_bps : rate_shifts_bps) {
        const Decimal shift_rate = shift_bps.div(bps_divisor, mode);
        const Decimal applied_rate = base_rate.add(shift_rate);
        const BondPricingResult res = BondPricer::price_with_rate(
            bond, pricing_date, applied_rate, "SCENARIO_SHIFT", 1, calendar, mode);

        points.push_back(ScenarioPoint{
            .rate_shift_bps = shift_bps,
            .applied_rate = applied_rate,
            .clean_price = res.clean_price,
            .dirty_price = res.dirty_price,
            .clean_price_delta = res.clean_price.sub(base.clean_price),
            .dirty_price_delta = res.dirty_price.sub(base.dirty_price),
            .macaulay_duration = res.macaulay_duration,
            .modified_duration = res.modified_duration,
            .convexity = res.convexity,
            .dv01 = res.dv01,
        });
    }

    return ScenarioReport{
        .bond_id = bond.id,
        .pricing_date = pricing_date,
        .base_rate = base_rate,
        .base_clean_price = base.clean_price,
        .base_dirty_price = base.dirty_price,
        .scenarios = std::move(points),
    };
}

ElasticityReport RiskAnalytics::estimate_demand_elasticity(
    const std::vector<DemandObservation>& observations,
    RoundingMode mode) {
    if (observations.size() < 2) {
        throw InvalidRiskInputError(
            "Demand elasticity estimation requires at least 2 observations");
    }

    const ObservationSource source_type = observations.front().source;
    std::vector<Decimal> ln_p;
    std::vector<Decimal> ln_q;
    ln_p.reserve(observations.size());
    ln_q.reserve(observations.size());

    for (const auto& obs : observations) {
        if (obs.source != source_type) {
            throw InvalidRiskInputError(
                "Cannot mix HistoricalObserved and Simulated demand observations");
        }
        if (!obs.price.is_positive() || !obs.quantity.is_positive()) {
            throw InvalidRiskInputError(
                "Demand observation price and quantity must be strictly positive");
        }
        ln_p.push_back(decimal_ln(obs.price, mode));
        ln_q.push_back(decimal_ln(obs.quantity, mode));
    }

    const int64_t n = static_cast<int64_t>(observations.size());
    Decimal sum_x = Decimal::zero();
    Decimal sum_y = Decimal::zero();
    for (std::size_t i = 0; i < observations.size(); ++i) {
        sum_x = sum_x.add(ln_p[i]);
        sum_y = sum_y.add(ln_q[i]);
    }
    const Decimal mean_x = sum_x.div_int(n, mode);
    const Decimal mean_y = sum_y.div_int(n, mode);

    Decimal sxx = Decimal::zero();
    Decimal syy = Decimal::zero();
    Decimal sxy = Decimal::zero();
    for (std::size_t i = 0; i < observations.size(); ++i) {
        const Decimal dx = ln_p[i].sub(mean_x);
        const Decimal dy = ln_q[i].sub(mean_y);
        sxx = sxx.add(dx.mul(dx, mode));
        syy = syy.add(dy.mul(dy, mode));
        sxy = sxy.add(dx.mul(dy, mode));
    }

    if (!sxx.is_positive()) {
        throw InvalidRiskInputError(
            "Demand observations must contain at least two distinct price levels");
    }

    const Decimal slope = sxy.div(sxx, mode);
    const Decimal intercept = mean_y.sub(slope.mul(mean_x, mode));

    Decimal r_squared = Decimal::one();
    if (syy.is_positive()) {
        const Decimal raw_r2 = sxy.mul(sxy, mode).div(sxx.mul(syy, mode), mode);
        if (raw_r2 > Decimal::one()) {
            r_squared = Decimal::one();
        } else if (raw_r2.is_negative()) {
            r_squared = Decimal::zero();
        } else {
            r_squared = raw_r2;
        }
    }

    std::vector<DemandObservation> sorted = observations;
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
        return a.price < b.price;
    });

    std::vector<ArcElasticitySegment> arcs;
    for (std::size_t i = 0; i + 1 < sorted.size(); ++i) {
        const auto& p1 = sorted[i];
        const auto& p2 = sorted[i + 1];
        if (p1.price == p2.price) {
            continue;
        }
        const Decimal mid_q = p1.quantity.add(p2.quantity).div_int(2, mode);
        const Decimal mid_p = p1.price.add(p2.price).div_int(2, mode);
        const Decimal pct_q = p2.quantity.sub(p1.quantity).div(mid_q, mode);
        const Decimal pct_p = p2.price.sub(p1.price).div(mid_p, mode);
        arcs.push_back(ArcElasticitySegment{
            .price_1 = p1.price,
            .quantity_1 = p1.quantity,
            .price_2 = p2.price,
            .quantity_2 = p2.quantity,
            .arc_elasticity = pct_q.div(pct_p, mode),
        });
    }

    std::string note = "Log-log OLS regression ln(Q) = b0 + epsilon * ln(P) with midpoint arc segments; source=";
    note += to_string(source_type);

    return ElasticityReport{
        .source_type = source_type,
        .observation_count = observations.size(),
        .log_log_elasticity = slope,
        .log_intercept = intercept,
        .r_squared = r_squared,
        .arc_segments = std::move(arcs),
        .methodology_note = std::move(note),
    };
}

}  // namespace yubi::risk

