#include "market_data/market_data.hpp"

#include "pricing/decimal_math.hpp"

namespace yubi::market_data {

namespace {

using yubi::pricing::CompoundingConvention;
using yubi::pricing::Decimal;
using yubi::pricing::decimal_exp;
using yubi::pricing::decimal_ln;
using yubi::pricing::decimal_pow;
using yubi::pricing::RoundingMode;

int compounding_periods(CompoundingConvention comp) {
    switch (comp) {
        case CompoundingConvention::Annual:
            return 1;
        case CompoundingConvention::Semiannual:
            return 2;
        case CompoundingConvention::Quarterly:
            return 4;
        case CompoundingConvention::Monthly:
            return 12;
        case CompoundingConvention::Continuous:
        case CompoundingConvention::Simple:
            return 0;
    }
    throw InvalidMarketDataError("Unsupported compounding convention");
}

void validate_rate_domain(const Decimal& rate,
                          const Decimal& time_years,
                          CompoundingConvention compounding) {
    if (time_years.is_negative()) {
        throw InvalidMarketDataError("Discount time cannot be negative");
    }
    if (compounding == CompoundingConvention::Simple) {
        const Decimal denom = Decimal::one().add(rate.mul(time_years));
        if (!denom.is_positive()) {
            throw InvalidMarketDataError("Simple compounding requires 1 + r*t > 0");
        }
        return;
    }
    if (compounding != CompoundingConvention::Continuous) {
        const int m = compounding_periods(compounding);
        const Decimal base = Decimal::one().add(rate.div_int(m));
        if (!base.is_positive()) {
            throw InvalidMarketDataError(
                "Periodic compounding requires rate > -compounding_frequency");
        }
    }
}

Decimal ln_df(const Decimal& rate,
              const Decimal& time_years,
              CompoundingConvention compounding,
              RoundingMode mode) {
    validate_rate_domain(rate, time_years, compounding);
    if (time_years.is_zero()) {
        return Decimal::zero();
    }
    if (compounding == CompoundingConvention::Continuous) {
        return rate.mul(time_years, mode).negate();
    }
    if (compounding == CompoundingConvention::Simple) {
        const Decimal denom = Decimal::one().add(rate.mul(time_years, mode));
        return decimal_ln(denom, mode).negate();
    }
    const int m = compounding_periods(compounding);
    const Decimal base = Decimal::one().add(rate.div_int(m, mode));
    return decimal_ln(base, mode).mul_int(-m).mul(time_years, mode);
}

Decimal rate_from_ln_df(const Decimal& ln_df_val,
                        const Decimal& time_years,
                        CompoundingConvention compounding,
                        RoundingMode mode) {
    if (!time_years.is_positive()) {
        throw InvalidMarketDataError("Cannot invert discount factor at t <= 0");
    }
    if (compounding == CompoundingConvention::Continuous) {
        return ln_df_val.negate().div(time_years, mode);
    }
    if (compounding == CompoundingConvention::Simple) {
        const Decimal inv_df = decimal_exp(ln_df_val.negate(), mode);
        return inv_df.sub(Decimal::one()).div(time_years, mode);
    }
    const int m = compounding_periods(compounding);
    const Decimal exponent = ln_df_val.negate().div(time_years.mul_int(m), mode);
    return decimal_exp(exponent, mode).sub(Decimal::one()).mul_int(m);
}

}  // namespace

std::string_view to_string(InterpolationMethod method) noexcept {
    switch (method) {
        case InterpolationMethod::Linear:
            return "Linear";
        case InterpolationMethod::LogLinearDiscount:
            return "LogLinearDiscount";
    }
    return "UNKNOWN";
}

InterpolationMethod parse_interpolation_method(std::string_view name) {
    if (name == "Linear" || name == "LINEAR") {
        return InterpolationMethod::Linear;
    }
    if (name == "LogLinearDiscount" || name == "LOG_LINEAR_DISCOUNT") {
        return InterpolationMethod::LogLinearDiscount;
    }
    throw InvalidMarketDataError("Unsupported curve interpolation method");
}

std::string_view to_string(ExtrapolationPolicy policy) noexcept {
    switch (policy) {
        case ExtrapolationPolicy::Reject:
            return "Reject";
        case ExtrapolationPolicy::Flat:
            return "Flat";
    }
    return "UNKNOWN";
}

ExtrapolationPolicy parse_extrapolation_policy(std::string_view name) {
    if (name == "Reject" || name == "REJECT") {
        return ExtrapolationPolicy::Reject;
    }
    if (name == "Flat" || name == "FLAT") {
        return ExtrapolationPolicy::Flat;
    }
    throw InvalidMarketDataError("Unsupported curve extrapolation policy");
}

Decimal compute_discount_factor(const Decimal& rate,
                                const Decimal& time_years,
                                CompoundingConvention compounding,
                                RoundingMode mode) {
    validate_rate_domain(rate, time_years, compounding);
    if (time_years.is_zero()) {
        return Decimal::one();
    }
    switch (compounding) {
        case CompoundingConvention::Continuous:
            return decimal_exp(rate.mul(time_years, mode).negate(), mode);
        case CompoundingConvention::Simple: {
            const Decimal denom = Decimal::one().add(rate.mul(time_years, mode));
            return Decimal::one().div(denom, mode);
        }
        case CompoundingConvention::Annual:
        case CompoundingConvention::Semiannual:
        case CompoundingConvention::Quarterly:
        case CompoundingConvention::Monthly: {
            const int m = compounding_periods(compounding);
            const Decimal base = Decimal::one().add(rate.div_int(m, mode));
            const Decimal exp_val = time_years.mul_int(-m);
            return decimal_pow(base, exp_val, mode);
        }
    }
    throw InvalidMarketDataError("Unsupported compounding convention");
}

YieldCurve::YieldCurve(std::string curve_id,
                       uint64_t version,
                       std::string currency,
                       CompoundingConvention compounding,
                       InterpolationMethod interpolation,
                       ExtrapolationPolicy extrapolation,
                       std::vector<YieldCurvePoint> points)
    : curve_id_(std::move(curve_id)),
      version_(version),
      currency_(std::move(currency)),
      compounding_(compounding),
      interpolation_(interpolation),
      extrapolation_(extrapolation),
      points_(std::move(points)) {
    if (curve_id_.empty()) {
        throw InvalidMarketDataError("YieldCurve curve_id cannot be empty");
    }
    if (version_ == 0) {
        throw InvalidMarketDataError("YieldCurve version must be >= 1");
    }
    if (currency_.size() != 3) {
        throw InvalidMarketDataError("YieldCurve currency must be a 3-letter ISO code");
    }
    if (points_.empty()) {
        throw InvalidMarketDataError("YieldCurve must contain at least one curve point");
    }

    for (std::size_t i = 0; i < points_.size(); ++i) {
        if (points_[i].tenor_years.is_negative()) {
            throw InvalidMarketDataError("YieldCurve tenor_years cannot be negative");
        }
        validate_rate_domain(points_[i].rate, points_[i].tenor_years, compounding_);
        if (i > 0 && points_[i].tenor_years <= points_[i - 1].tenor_years) {
            throw InvalidMarketDataError(
                "YieldCurve points must have strictly increasing tenor_years");
        }
    }
}

Decimal YieldCurve::rate_at(const Decimal& tenor_years, RoundingMode mode) const {
    if (tenor_years.is_negative()) {
        throw InvalidMarketDataError("Tenor cannot be negative");
    }

    const auto& front = points_.front();
    const auto& back = points_.back();

    if (tenor_years < front.tenor_years) {
        if (extrapolation_ == ExtrapolationPolicy::Reject) {
            throw MissingMarketDataError(
                "Requested tenor precedes minimum yield-curve node and extrapolation is Reject");
        }
        return front.rate;
    }
    if (tenor_years > back.tenor_years) {
        if (extrapolation_ == ExtrapolationPolicy::Reject) {
            throw MissingMarketDataError(
                "Requested tenor exceeds maximum yield-curve node and extrapolation is Reject");
        }
        return back.rate;
    }

    for (const auto& pt : points_) {
        if (pt.tenor_years == tenor_years) {
            return pt.rate;
        }
    }

    for (std::size_t i = 0; i + 1 < points_.size(); ++i) {
        const auto& p0 = points_[i];
        const auto& p1 = points_[i + 1];
        if (tenor_years > p0.tenor_years && tenor_years < p1.tenor_years) {
            const Decimal w =
                tenor_years.sub(p0.tenor_years).div(p1.tenor_years.sub(p0.tenor_years), mode);
            if (interpolation_ == InterpolationMethod::Linear) {
                return p0.rate.add(w.mul(p1.rate.sub(p0.rate), mode));
            }
            const Decimal ldf0 = ln_df(p0.rate, p0.tenor_years, compounding_, mode);
            const Decimal ldf1 = ln_df(p1.rate, p1.tenor_years, compounding_, mode);
            const Decimal ldf_t = ldf0.add(w.mul(ldf1.sub(ldf0), mode));
            return rate_from_ln_df(ldf_t, tenor_years, compounding_, mode);
        }
    }

    throw MissingMarketDataError("Failed to locate bracketing yield-curve interval");
}

Decimal YieldCurve::discount_factor_at(const Decimal& tenor_years, RoundingMode mode) const {
    if (tenor_years.is_zero()) {
        return Decimal::one();
    }
    if (interpolation_ == InterpolationMethod::LogLinearDiscount &&
        tenor_years >= points_.front().tenor_years &&
        tenor_years <= points_.back().tenor_years) {
        for (const auto& pt : points_) {
            if (pt.tenor_years == tenor_years) {
                return compute_discount_factor(pt.rate, tenor_years, compounding_, mode);
            }
        }
        for (std::size_t i = 0; i + 1 < points_.size(); ++i) {
            const auto& p0 = points_[i];
            const auto& p1 = points_[i + 1];
            if (tenor_years > p0.tenor_years && tenor_years < p1.tenor_years) {
                const Decimal w =
                    tenor_years.sub(p0.tenor_years).div(p1.tenor_years.sub(p0.tenor_years), mode);
                const Decimal ldf0 = ln_df(p0.rate, p0.tenor_years, compounding_, mode);
                const Decimal ldf1 = ln_df(p1.rate, p1.tenor_years, compounding_, mode);
                const Decimal ldf_t = ldf0.add(w.mul(ldf1.sub(ldf0), mode));
                return decimal_exp(ldf_t, mode);
            }
        }
    }
    const Decimal r = rate_at(tenor_years, mode);
    return compute_discount_factor(r, tenor_years, compounding_, mode);
}

MarketDataSnapshot::MarketDataSnapshot(std::string snapshot_id,
                                       uint64_t version,
                                       std::string source,
                                       std::string as_of_timestamp,
                                       int64_t as_of_epoch_seconds,
                                       int64_t max_staleness_seconds,
                                       std::map<std::string, MarketRateQuote> rates,
                                       std::map<std::string, YieldCurve> yield_curves)
    : snapshot_id_(std::move(snapshot_id)),
      version_(version),
      source_(std::move(source)),
      as_of_timestamp_(std::move(as_of_timestamp)),
      as_of_epoch_seconds_(as_of_epoch_seconds),
      max_staleness_seconds_(max_staleness_seconds),
      rates_(std::move(rates)),
      yield_curves_(std::move(yield_curves)) {
    if (snapshot_id_.empty()) {
        throw InvalidMarketDataError("MarketDataSnapshot snapshot_id cannot be empty");
    }
    if (version_ == 0) {
        throw InvalidMarketDataError("MarketDataSnapshot version must be >= 1");
    }
    if (source_.empty()) {
        throw InvalidMarketDataError("MarketDataSnapshot source cannot be empty");
    }
    if (as_of_timestamp_.empty()) {
        throw InvalidMarketDataError("MarketDataSnapshot as_of_timestamp cannot be empty");
    }
    if (max_staleness_seconds_ < 0) {
        throw InvalidMarketDataError("MarketDataSnapshot max_staleness_seconds cannot be negative");
    }
    for (const auto& [key, quote] : rates_) {
        if (key.empty() || quote.rate_id != key) {
            throw InvalidMarketDataError("Mismatched rate_id key in MarketDataSnapshot");
        }
        if (quote.source.empty() || quote.as_of_timestamp.empty()) {
            throw InvalidMarketDataError("MarketRateQuote must specify source and timestamp");
        }
    }
    for (const auto& [key, curve] : yield_curves_) {
        if (key.empty() || curve.curve_id() != key) {
            throw InvalidMarketDataError("Mismatched curve_id key in MarketDataSnapshot");
        }
    }
}

void MarketDataSnapshot::validate_freshness(int64_t evaluation_epoch_seconds) const {
    if (evaluation_epoch_seconds < as_of_epoch_seconds_) {
        throw StaleMarketDataError(
            "MarketDataSnapshot timestamp is in the future relative to evaluation time");
    }
    const int64_t age = evaluation_epoch_seconds - as_of_epoch_seconds_;
    if (age > max_staleness_seconds_) {
        throw StaleMarketDataError("MarketDataSnapshot exceeds maximum staleness threshold");
    }
}

const MarketRateQuote& MarketDataSnapshot::get_rate(const std::string& rate_id) const {
    auto it = rates_.find(rate_id);
    if (it == rates_.end()) {
        throw MissingMarketDataError("Missing required market rate: " + rate_id);
    }
    return it->second;
}

const YieldCurve& MarketDataSnapshot::get_curve(const std::string& curve_id) const {
    auto it = yield_curves_.find(curve_id);
    if (it == yield_curves_.end()) {
        throw MissingMarketDataError("Missing required yield curve: " + curve_id);
    }
    return it->second;
}

}  // namespace yubi::market_data
