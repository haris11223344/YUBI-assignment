#include "pricing/reference_validator.hpp"

#include <boost/multiprecision/cpp_dec_float.hpp>

#include "cashflow/cashflow.hpp"

namespace yubi::pricing {

namespace {

using boost::multiprecision::cpp_dec_float_50;
using yubi::cashflow::CashFlowGenerator;
using yubi::day_count::Date;
using yubi::day_count::DayCountContext;
using yubi::day_count::DayCountConvention;
using yubi::day_count::HolidayCalendar;

cpp_dec_float_50 to_ref(const Decimal& d) {
    return cpp_dec_float_50(d.to_string());
}

cpp_dec_float_50 ref_df(const cpp_dec_float_50& r,
                        const cpp_dec_float_50& t,
                        CompoundingConvention comp) {
    if (t == 0) {
        return cpp_dec_float_50(1);
    }
    switch (comp) {
        case CompoundingConvention::Continuous:
            return boost::multiprecision::exp(-r * t);
        case CompoundingConvention::Simple:
            return cpp_dec_float_50(1) / (cpp_dec_float_50(1) + r * t);
        case CompoundingConvention::Annual:
            return boost::multiprecision::pow(cpp_dec_float_50(1) + r, -t);
        case CompoundingConvention::Semiannual:
            return boost::multiprecision::pow(
                cpp_dec_float_50(1) + r / cpp_dec_float_50(2), -cpp_dec_float_50(2) * t);
        case CompoundingConvention::Quarterly:
            return boost::multiprecision::pow(
                cpp_dec_float_50(1) + r / cpp_dec_float_50(4), -cpp_dec_float_50(4) * t);
        case CompoundingConvention::Monthly:
            return boost::multiprecision::pow(
                cpp_dec_float_50(1) + r / cpp_dec_float_50(12), -cpp_dec_float_50(12) * t);
    }
    return cpp_dec_float_50(1);
}

int comp_m(CompoundingConvention comp) {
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
    return 0;
}

}  // namespace

ReferenceComparison ReferenceValidator::verify_against_boost(
    const BondInstrument& bond,
    const Date& pricing_date,
    const Decimal& discount_rate,
    const BondPricingResult& result,
    const Decimal& max_rel_tolerance,
    const HolidayCalendar& calendar) {
    const auto schedule = CashFlowGenerator::generate(bond, calendar);
    const cpp_dec_float_50 r = to_ref(discount_rate);

    cpp_dec_float_50 dirty = 0;
    cpp_dec_float_50 weighted_t = 0;
    cpp_dec_float_50 dp_dy = 0;
    cpp_dec_float_50 d2p_dy2 = 0;

    DayCountContext ctx;
    if (bond.day_count == DayCountConvention::ActActICMA) {
        ctx.frequency = bond.coupon_frequency;
        ctx.end_of_month = bond.end_of_month;
        for (const auto& p : schedule) {
            if (pricing_date >= p.accrual_start && pricing_date < p.accrual_end) {
                ctx.ref_start = p.accrual_start;
                ctx.ref_end = p.accrual_end;
                ctx.is_back_stub = p.is_back_stub;
                break;
            }
        }
        if (!ctx.ref_start.has_value()) {
            for (const auto& p : schedule) {
                if (p.accrual_end > pricing_date) {
                    ctx.ref_start = p.accrual_start;
                    ctx.ref_end = p.accrual_end;
                    ctx.is_back_stub = p.is_back_stub;
                    break;
                }
            }
        }
    } else {
        ctx.end_of_month = bond.end_of_month;
        ctx.thirty_360_eom = bond.end_of_month;
    }

    const int m = comp_m(bond.compounding);
    for (const auto& cf : schedule) {
        if (cf.payment_date > pricing_date) {
            const Decimal t_dec =
                yubi::day_count::year_fraction(pricing_date, cf.payment_date, bond.day_count, ctx);
            const cpp_dec_float_50 t = to_ref(t_dec);
            const cpp_dec_float_50 amt = to_ref(cf.total_amount);
            const cpp_dec_float_50 df = ref_df(r, t, bond.compounding);
            const cpp_dec_float_50 pv = amt * df;

            dirty += pv;
            weighted_t += t * pv;

            if (bond.compounding == CompoundingConvention::Continuous) {
                dp_dy -= t * pv;
                d2p_dy2 += t * t * pv;
            } else if (bond.compounding == CompoundingConvention::Simple) {
                dp_dy -= t * amt * df * df;
                d2p_dy2 += cpp_dec_float_50(2) * t * t * amt * df * df * df;
            } else {
                const cpp_dec_float_50 one_plus = cpp_dec_float_50(1) + r / cpp_dec_float_50(m);
                dp_dy -= t * pv / one_plus;
                d2p_dy2 += t * (t + cpp_dec_float_50(1) / cpp_dec_float_50(m)) * pv /
                           (one_plus * one_plus);
            }
        }
    }

    const Decimal accrued_dec = BondPricer::accrued_interest(bond, pricing_date, schedule);
    const cpp_dec_float_50 accrued = to_ref(accrued_dec);
    const cpp_dec_float_50 clean = dirty - accrued;
    const cpp_dec_float_50 mac_dur = weighted_t / dirty;
    const cpp_dec_float_50 mod_dur = -dp_dy / dirty;
    const cpp_dec_float_50 conv = d2p_dy2 / dirty;

    auto rel_err = [](const Decimal& actual, const cpp_dec_float_50& expected) {
        const cpp_dec_float_50 diff = boost::multiprecision::abs(to_ref(actual) - expected);
        const cpp_dec_float_50 scale =
            boost::multiprecision::max(cpp_dec_float_50(1), boost::multiprecision::abs(expected));
        return diff / scale;
    };

    cpp_dec_float_50 max_err = 0;
    max_err = boost::multiprecision::max(max_err, rel_err(result.dirty_price, dirty));
    max_err = boost::multiprecision::max(max_err, rel_err(result.clean_price, clean));
    max_err = boost::multiprecision::max(max_err, rel_err(result.accrued_interest, accrued));
    max_err = boost::multiprecision::max(max_err, rel_err(result.macaulay_duration, mac_dur));
    max_err = boost::multiprecision::max(max_err, rel_err(result.modified_duration, mod_dur));
    max_err = boost::multiprecision::max(max_err, rel_err(result.convexity, conv));

    const cpp_dec_float_50 tol = to_ref(max_rel_tolerance);

    return ReferenceComparison{
        .within_tolerance = (max_err <= tol),
        .ref_dirty_price = dirty.str(16),
        .ref_clean_price = clean.str(16),
        .ref_accrued_interest = accrued.str(16),
        .ref_macaulay_duration = mac_dur.str(16),
        .ref_modified_duration = mod_dur.str(16),
        .ref_convexity = conv.str(16),
        .max_relative_error = max_err.str(16),
    };
}

}  // namespace yubi::pricing

