#include "pricing/bond_pricer.hpp"

#include <algorithm>
#include <sstream>

namespace yubi::pricing {

namespace {

using yubi::cashflow::CashFlowGenerator;
using yubi::cashflow::CashFlowPeriod;
using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::DayCountContext;
using yubi::day_count::DayCountConvention;
using yubi::day_count::HolidayCalendar;
using yubi::market_data::compute_discount_factor;
using yubi::market_data::MarketDataSnapshot;
using yubi::market_data::MissingMarketDataError;
using yubi::market_data::YieldCurve;

int periodic_m(CompoundingConvention comp) {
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
    throw PricingError("Unsupported compounding convention");
}

DayCountContext make_time_context(const BondInstrument& bond,
                                  const Date& pricing_date,
                                  const std::vector<CashFlowPeriod>& schedule) {
    DayCountContext ctx;
    if (bond.day_count != DayCountConvention::ActActICMA) {
        ctx.thirty_360_eom = bond.end_of_month;
        ctx.end_of_month = bond.end_of_month;
        return ctx;
    }

    ctx.frequency = bond.coupon_frequency;
    ctx.end_of_month = bond.end_of_month;
    for (const auto& period : schedule) {
        if (pricing_date >= period.accrual_start && pricing_date < period.accrual_end) {
            ctx.ref_start = period.accrual_start;
            ctx.ref_end = period.accrual_end;
            ctx.is_back_stub = period.is_back_stub;
            return ctx;
        }
    }
    // Fallback to first upcoming period if pricing_date lies before first accrual_start
    for (const auto& period : schedule) {
        if (period.accrual_end > pricing_date) {
            ctx.ref_start = period.accrual_start;
            ctx.ref_end = period.accrual_end;
            ctx.is_back_stub = period.is_back_stub;
            return ctx;
        }
    }
    throw PricingError("No active coupon period found for ACT/ACT (ICMA) time calculation");
}

struct FutureCashFlow {
    CashFlowPeriod period;
    Decimal time_years;
};

std::vector<FutureCashFlow> extract_future_cashflows(
    const BondInstrument& bond,
    const Date& pricing_date,
    const std::vector<CashFlowPeriod>& schedule,
    RoundingMode mode) {
    if (pricing_date < bond.issue_date) {
        throw PricingError("Pricing date cannot precede bond issue date");
    }
    if (pricing_date >= bond.maturity_date) {
        throw PricingError("Cannot price bond on or after maturity date");
    }

    const DayCountContext ctx = make_time_context(bond, pricing_date, schedule);
    std::vector<FutureCashFlow> future;
    for (const auto& cf : schedule) {
        if (cf.payment_date > pricing_date) {
            const Decimal t = yubi::day_count::year_fraction(
                pricing_date, cf.payment_date, bond.day_count, ctx, mode);
            if (!t.is_positive()) {
                throw PricingError("Future cash flow must have strictly positive discount time");
            }
            future.push_back(FutureCashFlow{cf, t});
        }
    }
    if (future.empty()) {
        throw PricingError("Bond has no remaining future cash flows after pricing date");
    }
    return future;
}

struct PvEval {
    Decimal pv;
    Decimal dp_dy;
    Decimal d2p_dy2;
    Decimal weighted_t_pv;
};

PvEval evaluate_pv_and_derivatives(const std::vector<FutureCashFlow>& future,
                                   const Decimal& rate,
                                   CompoundingConvention comp,
                                   RoundingMode mode) {
    PvEval out;
    const int m = periodic_m(comp);

    for (const auto& item : future) {
        const Decimal& cf = item.period.total_amount;
        const Decimal& t = item.time_years;
        const Decimal df = compute_discount_factor(rate, t, comp, mode);
        const Decimal pv = cf.mul(df, mode);
        out.pv = out.pv.add(pv);
        out.weighted_t_pv = out.weighted_t_pv.add(t.mul(pv, mode));

        if (comp == CompoundingConvention::Continuous) {
            // dDF/dy = -t * DF, d2DF/dy2 = t^2 * DF
            const Decimal d1 = t.mul(pv, mode).negate();
            const Decimal d2 = t.mul(t, mode).mul(pv, mode);
            out.dp_dy = out.dp_dy.add(d1);
            out.d2p_dy2 = out.d2p_dy2.add(d2);
        } else if (comp == CompoundingConvention::Simple) {
            // DF = 1 / (1 + y*t); dDF/dy = -t * DF^2; d2DF/dy2 = 2 * t^2 * DF^3
            const Decimal df2 = df.mul(df, mode);
            const Decimal d1 = t.mul(cf, mode).mul(df2, mode).negate();
            const Decimal d2 = t.mul(t, mode).mul(cf, mode).mul(df2, mode).mul(df, mode).mul_int(2);
            out.dp_dy = out.dp_dy.add(d1);
            out.d2p_dy2 = out.d2p_dy2.add(d2);
        } else {
            // DF = (1 + y/m)^(-m*t)
            // dDF/dy = -t * DF / (1 + y/m)
            // d2DF/dy2 = t * (t + 1/m) * DF / (1 + y/m)^2
            const Decimal one_plus = Decimal::one().add(rate.div_int(m, mode));
            const Decimal inv_one_plus = Decimal::one().div(one_plus, mode);
            const Decimal d1 = t.mul(pv, mode).mul(inv_one_plus, mode).negate();
            const Decimal t_plus_inv_m = t.add(Decimal::one().div_int(m, mode));
            const Decimal d2 = t.mul(t_plus_inv_m, mode)
                                   .mul(pv, mode)
                                   .mul(inv_one_plus, mode)
                                   .mul(inv_one_plus, mode);
            out.dp_dy = out.dp_dy.add(d1);
            out.d2p_dy2 = out.d2p_dy2.add(d2);
        }
    }

    return out;
}

Decimal solve_ytm_from_future(const BondInstrument& bond,
                              const std::vector<FutureCashFlow>& future,
                              const Decimal& target_dirty_price,
                              RoundingMode mode) {
    if (!target_dirty_price.is_positive()) {
        throw YtmConvergenceError("Target dirty price must be strictly positive to solve YTM");
    }

    Decimal max_t = Decimal::zero();
    for (const auto& item : future) {
        if (item.time_years > max_t) {
            max_t = item.time_years;
        }
    }

    const CompoundingConvention comp = bond.compounding;
    const int m = periodic_m(comp);
    const Decimal eps_domain = Decimal::from_string("0.0001");
    Decimal domain_min = Decimal::from_int(-50);
    if (comp == CompoundingConvention::Simple) {
        domain_min = Decimal::one().div(max_t, mode).negate().add(eps_domain);
    } else if (comp != CompoundingConvention::Continuous) {
        domain_min = Decimal::from_int(-m).add(eps_domain);
    }

    auto f_eval = [&](const Decimal& y) -> PvEval {
        return evaluate_pv_and_derivatives(future, y, comp, mode);
    };

    Decimal lo = Decimal::zero();
    Decimal hi = Decimal::from_string("0.10");
    if (lo <= domain_min) {
        lo = domain_min.add(eps_domain);
    }

    Decimal f_lo = f_eval(lo).pv.sub(target_dirty_price);
    if (f_lo.is_zero()) {
        return lo;
    }

    // Expand lower bracket if price > undiscounted sum (negative YTM)
    if (f_lo.is_negative()) {
        hi = lo;
        Decimal step = Decimal::from_string("0.05");
        bool bracketed = false;
        for (int iter = 0; iter < 40; ++iter) {
            Decimal cand = lo.sub(step);
            if (cand <= domain_min) {
                cand = domain_min.add(lo.sub(domain_min).div_int(2, mode));
            }
            if (cand <= domain_min || cand == lo) {
                break;
            }
            lo = cand;
            f_lo = f_eval(lo).pv.sub(target_dirty_price);
            if (!f_lo.is_negative()) {
                bracketed = true;
                break;
            }
            step = step.mul_int(2);
        }
        if (!bracketed) {
            throw YtmConvergenceError("Target dirty price exceeds maximum solvable negative-yield bound");
        }
    } else {
        // Expand upper bracket until PV(hi) <= target_dirty_price
        Decimal f_hi = f_eval(hi).pv.sub(target_dirty_price);
        bool bracketed = !f_hi.is_positive();
        for (int iter = 0; iter < 30 && !bracketed; ++iter) {
            lo = hi;
            f_lo = f_hi;
            hi = hi.mul_int(2);
            if (hi > Decimal::from_int(100)) {
                break;
            }
            f_hi = f_eval(hi).pv.sub(target_dirty_price);
            if (!f_hi.is_positive()) {
                bracketed = true;
                break;
            }
        }
        if (!bracketed) {
            throw YtmConvergenceError("Target dirty price below minimum solvable positive-yield bound");
        }
    }

    // Initial guess: bond coupon rate if inside (lo, hi), else midpoint
    Decimal y = (bond.coupon_rate > lo && bond.coupon_rate < hi)
                    ? bond.coupon_rate
                    : lo.add(hi).div_int(2, mode);

    const Decimal price_tol =
        Decimal::from_string("0.00000001").mul(std::max(Decimal::one(), target_dirty_price), mode);
    const Decimal rate_tol = Decimal::from_string("0.00000000001");  // 1e-11
    const Decimal min_deriv = Decimal::from_string("0.0000000001");

    for (int iter = 0; iter < 120; ++iter) {
        const PvEval eval = f_eval(y);
        const Decimal diff = eval.pv.sub(target_dirty_price);

        if (diff.abs() <= price_tol && hi.sub(lo) <= Decimal::from_string("0.000000001")) {
            return y;
        }
        if (diff.is_zero() || hi.sub(lo) <= rate_tol) {
            return y;
        }

        if (diff.is_positive()) {
            lo = y;
        } else {
            hi = y;
        }

        Decimal y_next = lo.add(hi).div_int(2, mode);
        if (eval.dp_dy.abs() > min_deriv) {
            const Decimal newton = y.sub(diff.div(eval.dp_dy, mode));
            if (newton > lo && newton < hi) {
                y_next = newton;
            }
        }

        if (y_next.sub(y).abs() <= rate_tol && diff.abs() <= price_tol) {
            return y_next;
        }
        y = y_next;
    }

    throw YtmConvergenceError("YTM root-finding did not converge within 120 iterations");
}

std::string build_conventions_summary(const BondInstrument& bond,
                                      const HolidayCalendar& calendar) {
    std::ostringstream oss;
    oss << "type=" << to_string(bond.bond_type)
        << ";freq=" << to_string(bond.coupon_frequency)
        << ";dc=" << yubi::day_count::to_string(bond.day_count)
        << ";bdc=" << yubi::day_count::to_string(bond.business_day_convention)
        << ";comp=" << to_string(bond.compounding)
        << ";stub=" << to_string(bond.stub_convention)
        << ";eom=" << (bond.end_of_month ? "true" : "false")
        << ";cal=" << calendar.name();
    return oss.str();
}

BondPricingResult finalize_pricing_result(
    const BondInstrument& bond,
    const Date& pricing_date,
    const std::string& snapshot_id,
    uint64_t snapshot_version,
    const HolidayCalendar& calendar,
    const std::vector<CashFlowPeriod>& schedule,
    const std::vector<FutureCashFlow>& future,
    std::vector<PricedCashFlow> priced_flows,
    const Decimal& dirty_price,
    const Decimal& accrued,
    const Decimal& ytm,
    RoundingMode mode) {
    Decimal total_future_cf = Decimal::zero();
    for (const auto& f : priced_flows) {
        total_future_cf = total_future_cf.add(f.period.total_amount);
    }

    const PvEval risk_eval = evaluate_pv_and_derivatives(future, ytm, bond.compounding, mode);
    const Decimal denom_pv = dirty_price.is_positive() ? dirty_price : risk_eval.pv;

    const Decimal mac_dur =
        denom_pv.is_positive() ? risk_eval.weighted_t_pv.div(denom_pv, mode) : Decimal::zero();
    const Decimal mod_dur =
        denom_pv.is_positive() ? risk_eval.dp_dy.negate().div(denom_pv, mode) : Decimal::zero();
    const Decimal convexity =
        denom_pv.is_positive() ? risk_eval.d2p_dy2.div(denom_pv, mode) : Decimal::zero();

    // DV01 via exact +1bp upward shift on YTM: P(y) - P(y + 0.0001)
    const Decimal one_bp = Decimal::from_string("0.0001");
    const Decimal shifted_pv =
        evaluate_pv_and_derivatives(future, ytm.add(one_bp), bond.compounding, mode).pv;
    const Decimal dv01 = denom_pv.sub(shifted_pv);

    (void)schedule;

    return BondPricingResult{
        .bond_id = bond.id,
        .pricing_date = pricing_date,
        .snapshot_id = snapshot_id,
        .snapshot_version = snapshot_version,
        .engine_version = std::string(kEngineVersion),
        .clean_price = dirty_price.sub(accrued),
        .dirty_price = dirty_price,
        .accrued_interest = accrued,
        .ytm = ytm,
        .total_future_cashflows = total_future_cf,
        .macaulay_duration = mac_dur,
        .modified_duration = mod_dur,
        .convexity = convexity,
        .dv01 = dv01,
        .cash_flows = std::move(priced_flows),
        .conventions_summary = build_conventions_summary(bond, calendar),
    };
}

}  // namespace

Decimal BondPricer::accrued_interest(const BondInstrument& bond,
                                     const Date& pricing_date,
                                     const std::vector<CashFlowPeriod>& schedule,
                                     RoundingMode mode) {
    if (bond.bond_type == BondType::ZeroCoupon || bond.coupon_rate.is_zero()) {
        return Decimal::zero();
    }
    if (pricing_date <= bond.issue_date || pricing_date >= bond.maturity_date) {
        return Decimal::zero();
    }

    Decimal total_accrued = Decimal::zero();
    for (const auto& period : schedule) {
        if (pricing_date > period.accrual_start && pricing_date < period.accrual_end) {
            DayCountContext ctx;
            ctx.ref_start = period.accrual_start;
            ctx.ref_end = period.accrual_end;
            ctx.frequency = bond.coupon_frequency;
            ctx.end_of_month = bond.end_of_month;
            ctx.thirty_360_eom = bond.end_of_month;
            ctx.is_back_stub = period.is_back_stub;

            const Decimal ai_yf = yubi::day_count::year_fraction(
                period.accrual_start, pricing_date, bond.day_count, ctx, mode);
            total_accrued =
                total_accrued.add(bond.face_value.mul(bond.coupon_rate, mode).mul(ai_yf, mode));
        } else if (pricing_date >= period.accrual_end && pricing_date < period.payment_date) {
            // Coupon period has finished accruing but payment was shifted by BDC past pricing_date.
            total_accrued = total_accrued.add(period.coupon_amount);
        }
    }

    return total_accrued;
}

Decimal BondPricer::calculate_ytm(const BondInstrument& bond,
                                  const Date& pricing_date,
                                  const Decimal& target_dirty_price,
                                  const std::vector<CashFlowPeriod>& schedule,
                                  RoundingMode mode) {
    bond.validate();
    const auto future = extract_future_cashflows(bond, pricing_date, schedule, mode);
    return solve_ytm_from_future(bond, future, target_dirty_price, mode);
}

BondPricingResult BondPricer::price_with_rate(const BondInstrument& bond,
                                              const Date& pricing_date,
                                              const Decimal& discount_rate,
                                              const std::string& snapshot_id,
                                              uint64_t snapshot_version,
                                              const HolidayCalendar& calendar,
                                              RoundingMode mode) {
    bond.validate();
    if (snapshot_id.empty()) {
        throw PricingError("snapshot_id cannot be empty");
    }

    const auto schedule = CashFlowGenerator::generate(bond, calendar, mode);
    const auto future = extract_future_cashflows(bond, pricing_date, schedule, mode);
    const Decimal accrued = accrued_interest(bond, pricing_date, schedule, mode);

    std::vector<PricedCashFlow> priced_flows;
    priced_flows.reserve(future.size());
    Decimal dirty_price = Decimal::zero();

    for (const auto& item : future) {
        const Decimal df =
            compute_discount_factor(discount_rate, item.time_years, bond.compounding, mode);
        const Decimal pv = item.period.total_amount.mul(df, mode);
        dirty_price = dirty_price.add(pv);
        priced_flows.push_back(PricedCashFlow{
            .period = item.period,
            .time_years = item.time_years,
            .discount_factor = df,
            .present_value = pv,
        });
    }

    return finalize_pricing_result(bond,
                                   pricing_date,
                                   snapshot_id,
                                   snapshot_version,
                                   calendar,
                                   schedule,
                                   future,
                                   std::move(priced_flows),
                                   dirty_price,
                                   accrued,
                                   discount_rate,
                                   mode);
}

BondPricingResult BondPricer::price_with_snapshot(
    const BondInstrument& bond,
    const Date& pricing_date,
    const std::shared_ptr<const MarketDataSnapshot>& snapshot,
    const std::string& rate_or_curve_id,
    bool use_curve,
    std::optional<int64_t> evaluation_epoch_seconds,
    const HolidayCalendar& calendar,
    RoundingMode mode) {
    if (!snapshot) {
        throw MissingMarketDataError("MarketDataSnapshot is null");
    }
    if (evaluation_epoch_seconds.has_value()) {
        snapshot->validate_freshness(*evaluation_epoch_seconds);
    }

    if (!use_curve) {
        const auto& quote = snapshot->get_rate(rate_or_curve_id);
        return price_with_rate(bond,
                               pricing_date,
                               quote.rate,
                               snapshot->snapshot_id(),
                               snapshot->version(),
                               calendar,
                               mode);
    }

    bond.validate();
    const YieldCurve& curve = snapshot->get_curve(rate_or_curve_id);
    if (curve.currency() != bond.currency) {
        throw PricingError("YieldCurve currency does not match bond currency");
    }

    const auto schedule = CashFlowGenerator::generate(bond, calendar, mode);
    const auto future = extract_future_cashflows(bond, pricing_date, schedule, mode);
    const Decimal accrued = accrued_interest(bond, pricing_date, schedule, mode);

    std::vector<PricedCashFlow> priced_flows;
    priced_flows.reserve(future.size());
    Decimal dirty_price = Decimal::zero();

    for (const auto& item : future) {
        const Decimal df = curve.discount_factor_at(item.time_years, mode);
        const Decimal pv = item.period.total_amount.mul(df, mode);
        dirty_price = dirty_price.add(pv);
        priced_flows.push_back(PricedCashFlow{
            .period = item.period,
            .time_years = item.time_years,
            .discount_factor = df,
            .present_value = pv,
        });
    }

    const Decimal ytm = solve_ytm_from_future(bond, future, dirty_price, mode);

    return finalize_pricing_result(bond,
                                   pricing_date,
                                   snapshot->snapshot_id(),
                                   snapshot->version(),
                                   calendar,
                                   schedule,
                                   future,
                                   std::move(priced_flows),
                                   dirty_price,
                                   accrued,
                                   ytm,
                                   mode);
}

}  // namespace yubi::pricing
