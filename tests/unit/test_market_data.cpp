#include <gtest/gtest.h>

#include <memory>

#include "market_data/market_data.hpp"

namespace {

using yubi::market_data::compute_discount_factor;
using yubi::market_data::ExtrapolationPolicy;
using yubi::market_data::InterpolationMethod;
using yubi::market_data::InvalidMarketDataError;
using yubi::market_data::MarketDataSnapshot;
using yubi::market_data::MarketRateQuote;
using yubi::market_data::MissingMarketDataError;
using yubi::market_data::StaleMarketDataError;
using yubi::market_data::YieldCurve;
using yubi::market_data::YieldCurvePoint;
using yubi::pricing::CompoundingConvention;
using yubi::pricing::Decimal;

TEST(MarketDataTest, YieldCurveLinearAndLogLinearInterpolation) {
    YieldCurve linear_curve(
        "USD_GOVT",
        1,
        "USD",
        CompoundingConvention::Continuous,
        InterpolationMethod::Linear,
        ExtrapolationPolicy::Reject,
        {
            {Decimal::from_string("1"), Decimal::from_string("0.04")},
            {Decimal::from_string("3"), Decimal::from_string("0.05")},
        });

    EXPECT_EQ(linear_curve.rate_at(Decimal::from_string("2")), Decimal::from_string("0.045"));
    EXPECT_THROW((void)linear_curve.rate_at(Decimal::from_string("0.5")), MissingMarketDataError);
    EXPECT_THROW((void)linear_curve.rate_at(Decimal::from_string("5.0")), MissingMarketDataError);

    YieldCurve flat_curve(
        "USD_GOVT_FLAT",
        1,
        "USD",
        CompoundingConvention::Continuous,
        InterpolationMethod::LogLinearDiscount,
        ExtrapolationPolicy::Flat,
        {
            {Decimal::from_string("1"), Decimal::from_string("0.04")},
            {Decimal::from_string("3"), Decimal::from_string("0.05")},
        });

    EXPECT_EQ(flat_curve.rate_at(Decimal::from_string("0.5")), Decimal::from_string("0.04"));
    EXPECT_EQ(flat_curve.rate_at(Decimal::from_string("5.0")), Decimal::from_string("0.05"));

    // Log-linear discount at t=2 should equal geometric mean of DF(1) and DF(3)?
    // Wait: ln DF(2) = 0.5 * ln DF(1) + 0.5 * ln DF(3) = 0.5*(-0.04) + 0.5*(-0.15) = -0.095
    // => implied continuous zero rate r(2) = 0.095 / 2 = 0.0475
    const Decimal implied_r2 = flat_curve.rate_at(Decimal::from_string("2"));
    EXPECT_LE((implied_r2 - Decimal::from_string("0.0475")).abs(),
              Decimal::from_string("0.0000000001"));
}

TEST(MarketDataTest, SnapshotValidationStalenessAndMissingKeys) {
    YieldCurve curve(
        "USD_OIS",
        2,
        "USD",
        CompoundingConvention::Semiannual,
        InterpolationMethod::Linear,
        ExtrapolationPolicy::Reject,
        {
            {Decimal::from_string("0.5"), Decimal::from_string("0.045")},
            {Decimal::from_string("5.0"), Decimal::from_string("0.055")},
        });

    MarketRateQuote quote{
        .rate_id = "USD_5Y_BENCH",
        .rate = Decimal::from_string("0.05"),
        .source = "EVAL_SNAPSHOT",
        .as_of_timestamp = "2026-01-15T10:00:00Z",
    };

    MarketDataSnapshot snap(
        "SNAP-20260115-01",
        1,
        "EVAL_FEED",
        "2026-01-15T10:00:00Z",
        1768471200,
        300,
        {{"USD_5Y_BENCH", quote}},
        {{"USD_OIS", curve}});

    EXPECT_NO_THROW(snap.validate_freshness(1768471400));
    EXPECT_THROW(snap.validate_freshness(1768471600), StaleMarketDataError);
    EXPECT_THROW(snap.validate_freshness(1768471100), StaleMarketDataError);

    EXPECT_EQ(snap.get_rate("USD_5Y_BENCH").rate, Decimal::from_string("0.05"));
    EXPECT_THROW((void)snap.get_rate("MISSING_RATE"), MissingMarketDataError);
    EXPECT_THROW((void)snap.get_curve("MISSING_CURVE"), MissingMarketDataError);
}

TEST(MarketDataTest, RejectInvalidCurveAndRateDomain) {
    // Non-increasing tenors rejected
    EXPECT_THROW((void)YieldCurve("BAD", 1, "USD", CompoundingConvention::Annual,
                                  InterpolationMethod::Linear, ExtrapolationPolicy::Reject,
                                  {
                                      {Decimal::from_string("2"), Decimal::from_string("0.04")},
                                      {Decimal::from_string("1"), Decimal::from_string("0.05")},
                                  }),
                 InvalidMarketDataError);

    // Rate <= -100% under annual compounding rejected
    EXPECT_THROW((void)compute_discount_factor(Decimal::from_int(-1), Decimal::one(),
                                               CompoundingConvention::Annual),
                 InvalidMarketDataError);
}

}  // namespace

