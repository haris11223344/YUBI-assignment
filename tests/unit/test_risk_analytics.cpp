#include <gtest/gtest.h>

#include "risk/risk_analytics.hpp"

namespace {

using yubi::day_count::BusinessDayConvention;
using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::DayCountConvention;
using yubi::pricing::BondInstrument;
using yubi::pricing::BondType;
using yubi::pricing::CompoundingConvention;
using yubi::pricing::Decimal;
using yubi::risk::DemandObservation;
using yubi::risk::ElasticityReport;
using yubi::risk::InvalidRiskInputError;
using yubi::risk::ObservationSource;
using yubi::risk::RiskAnalytics;
using yubi::risk::ScenarioReport;

TEST(RiskAnalyticsTest, ScenariosAreStrictlyMonotonicInRate) {
    BondInstrument bond;
    bond.id = "UST-10Y";
    bond.bond_type = BondType::FixedRate;
    bond.face_value = Decimal::from_int(1000);
    bond.coupon_rate = Decimal::from_string("0.05");
    bond.issue_date = Date::parse_iso("2024-01-15");
    bond.maturity_date = Date::parse_iso("2034-01-15");
    bond.coupon_frequency = CouponFrequency::Semiannual;
    bond.day_count = DayCountConvention::ActActICMA;
    bond.business_day_convention = BusinessDayConvention::Unadjusted;
    bond.compounding = CompoundingConvention::Semiannual;

    const ScenarioReport report = RiskAnalytics::compute_scenarios(
        bond,
        Date::parse_iso("2024-01-15"),
        Decimal::from_string("0.05"),
        {Decimal::from_int(-100), Decimal::from_int(0), Decimal::from_int(100)});

    ASSERT_EQ(report.scenarios.size(), 3U);
    EXPECT_GT(report.scenarios[0].dirty_price, report.scenarios[1].dirty_price);
    EXPECT_GT(report.scenarios[1].dirty_price, report.scenarios[2].dirty_price);
    EXPECT_EQ(report.scenarios[1].dirty_price_delta, Decimal::zero());
    EXPECT_GT(report.scenarios[1].convexity, Decimal::zero());
}

TEST(RiskAnalyticsTest, DemandElasticityExactPowerLawAndValidation) {
    // Q = 1000 * (P / 100)^(-1.5) -> exact elasticity = -1.5, R^2 = 1.0
    const std::vector<DemandObservation> obs = {
        {"obs-1", Decimal::from_string("95"), Decimal::from_string("1079.977212721215"),
         ObservationSource::HistoricalObserved},
        {"obs-2", Decimal::from_string("100"), Decimal::from_string("1000"),
         ObservationSource::HistoricalObserved},
        {"obs-3", Decimal::from_string("105"), Decimal::from_string("929.428640903365"),
         ObservationSource::HistoricalObserved},
    };

    const ElasticityReport rep = RiskAnalytics::estimate_demand_elasticity(obs);
    EXPECT_EQ(rep.source_type, ObservationSource::HistoricalObserved);
    EXPECT_EQ(rep.observation_count, 3U);
    EXPECT_LE((rep.log_log_elasticity - Decimal::from_string("-1.5")).abs(),
              Decimal::from_string("0.000001"));
    EXPECT_LE((rep.r_squared - Decimal::one()).abs(), Decimal::from_string("0.000001"));
    ASSERT_EQ(rep.arc_segments.size(), 2U);
    EXPECT_LT(rep.arc_segments[0].arc_elasticity, Decimal::zero());

    // Reject mixing HistoricalObserved and Simulated
    std::vector<DemandObservation> mixed = obs;
    mixed[1].source = ObservationSource::Simulated;
    EXPECT_THROW((void)RiskAnalytics::estimate_demand_elasticity(mixed), InvalidRiskInputError);

    // Reject < 2 observations or non-positive values or identical prices
    EXPECT_THROW((void)RiskAnalytics::estimate_demand_elasticity({obs[0]}), InvalidRiskInputError);
    EXPECT_THROW((void)RiskAnalytics::estimate_demand_elasticity({
                     {"a", Decimal::from_int(100), Decimal::from_int(10),
                      ObservationSource::Simulated},
                     {"b", Decimal::from_int(100), Decimal::from_int(20),
                      ObservationSource::Simulated},
                 }),
                 InvalidRiskInputError);
}

}  // namespace
