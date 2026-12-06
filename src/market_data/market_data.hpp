#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "pricing/bond_instrument.hpp"
#include "pricing/decimal.hpp"

namespace yubi::market_data {

enum class InterpolationMethod {
    Linear,
    LogLinearDiscount
};

enum class ExtrapolationPolicy {
    Reject,  ///< Never fabricate rates outside observed curve tenors
    Flat     ///< Flat-forward/flat-zero edge extrapolation when explicitly opted in
};

class MarketDataError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class InvalidMarketDataError : public MarketDataError {
public:
    using MarketDataError::MarketDataError;
};

class MissingMarketDataError : public MarketDataError {
public:
    using MarketDataError::MarketDataError;
};

class StaleMarketDataError : public MarketDataError {
public:
    using MarketDataError::MarketDataError;
};

[[nodiscard]] std::string_view to_string(InterpolationMethod method) noexcept;
[[nodiscard]] InterpolationMethod parse_interpolation_method(std::string_view name);

[[nodiscard]] std::string_view to_string(ExtrapolationPolicy policy) noexcept;
[[nodiscard]] ExtrapolationPolicy parse_extrapolation_policy(std::string_view name);

/// Computes a deterministic discount factor DF(t) for rate r, time t >= 0, and compounding.
[[nodiscard]] yubi::pricing::Decimal compute_discount_factor(
    const yubi::pricing::Decimal& rate,
    const yubi::pricing::Decimal& time_years,
    yubi::pricing::CompoundingConvention compounding,
    yubi::pricing::RoundingMode mode = yubi::pricing::RoundingMode::HalfEven);

struct YieldCurvePoint {
    yubi::pricing::Decimal tenor_years;
    yubi::pricing::Decimal rate;
};

/// Immutable validated yield curve with explicit interpolation and extrapolation policy.
class YieldCurve {
public:
    YieldCurve(std::string curve_id,
               uint64_t version,
               std::string currency,
               yubi::pricing::CompoundingConvention compounding,
               InterpolationMethod interpolation,
               ExtrapolationPolicy extrapolation,
               std::vector<YieldCurvePoint> points);

    [[nodiscard]] const std::string& curve_id() const noexcept { return curve_id_; }
    [[nodiscard]] uint64_t version() const noexcept { return version_; }
    [[nodiscard]] const std::string& currency() const noexcept { return currency_; }
    [[nodiscard]] yubi::pricing::CompoundingConvention compounding() const noexcept {
        return compounding_;
    }
    [[nodiscard]] InterpolationMethod interpolation() const noexcept { return interpolation_; }
    [[nodiscard]] ExtrapolationPolicy extrapolation() const noexcept { return extrapolation_; }
    [[nodiscard]] const std::vector<YieldCurvePoint>& points() const noexcept { return points_; }

    /// Evaluates the interpolated zero rate at `tenor_years` (> 0, or == 0 if 0-tenor node exists).
    [[nodiscard]] yubi::pricing::Decimal rate_at(
        const yubi::pricing::Decimal& tenor_years,
        yubi::pricing::RoundingMode mode = yubi::pricing::RoundingMode::HalfEven) const;

    /// Evaluates the discount factor DF(t) at `tenor_years` (>= 0).
    [[nodiscard]] yubi::pricing::Decimal discount_factor_at(
        const yubi::pricing::Decimal& tenor_years,
        yubi::pricing::RoundingMode mode = yubi::pricing::RoundingMode::HalfEven) const;

private:
    std::string curve_id_;
    uint64_t version_;
    std::string currency_;
    yubi::pricing::CompoundingConvention compounding_;
    InterpolationMethod interpolation_;
    ExtrapolationPolicy extrapolation_;
    std::vector<YieldCurvePoint> points_;
};

struct MarketRateQuote {
    std::string rate_id;
    yubi::pricing::Decimal rate;
    std::string source;
    std::string as_of_timestamp;
};

/// Immutable point-in-time market-data snapshot for reproducible pricing calculations.
class MarketDataSnapshot {
public:
    MarketDataSnapshot(std::string snapshot_id,
                       uint64_t version,
                       std::string source,
                       std::string as_of_timestamp,
                       int64_t as_of_epoch_seconds,
                       int64_t max_staleness_seconds,
                       std::map<std::string, MarketRateQuote> rates,
                       std::map<std::string, YieldCurve> yield_curves);

    [[nodiscard]] const std::string& snapshot_id() const noexcept { return snapshot_id_; }
    [[nodiscard]] uint64_t version() const noexcept { return version_; }
    [[nodiscard]] const std::string& source() const noexcept { return source_; }
    [[nodiscard]] const std::string& as_of_timestamp() const noexcept { return as_of_timestamp_; }
    [[nodiscard]] int64_t as_of_epoch_seconds() const noexcept { return as_of_epoch_seconds_; }
    [[nodiscard]] int64_t max_staleness_seconds() const noexcept { return max_staleness_seconds_; }
    [[nodiscard]] const std::map<std::string, MarketRateQuote>& rates() const noexcept {
        return rates_;
    }
    [[nodiscard]] const std::map<std::string, YieldCurve>& yield_curves() const noexcept {
        return yield_curves_;
    }

    /// Validates that snapshot age relative to `evaluation_epoch_seconds` does not exceed max_staleness_seconds.
    void validate_freshness(int64_t evaluation_epoch_seconds) const;

    [[nodiscard]] const MarketRateQuote& get_rate(const std::string& rate_id) const;
    [[nodiscard]] const YieldCurve& get_curve(const std::string& curve_id) const;

private:
    std::string snapshot_id_;
    uint64_t version_;
    std::string source_;
    std::string as_of_timestamp_;
    int64_t as_of_epoch_seconds_;
    int64_t max_staleness_seconds_;
    std::map<std::string, MarketRateQuote> rates_;
    std::map<std::string, YieldCurve> yield_curves_;
};

}  // namespace yubi::market_data

