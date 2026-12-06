#include "cashflow/cashflow.hpp"

#include <algorithm>
#include <optional>
#include <vector>

namespace yubi::cashflow {

namespace {

using yubi::day_count::CouponFrequency;
using yubi::day_count::Date;
using yubi::day_count::DayCountContext;
using yubi::day_count::HolidayCalendar;
using yubi::pricing::BondInstrument;
using yubi::pricing::BondType;
using yubi::pricing::Decimal;
using yubi::pricing::RoundingMode;
using yubi::pricing::StubConvention;

int months_per_period(CouponFrequency freq) {
    switch (freq) {
        case CouponFrequency::Zero:
            throw InvalidScheduleError("Zero frequency has no periodic coupon step");
        case CouponFrequency::Annual:
            return 12;
        case CouponFrequency::Semiannual:
            return 6;
        case CouponFrequency::Quarterly:
            return 3;
        case CouponFrequency::Monthly:
            return 1;
    }
    throw InvalidScheduleError("Unsupported coupon frequency");
}

bool is_regular_step(const Date& start, const Date& end, int months_step, bool eom) {
    return start.add_months(months_step, eom) == end ||
           end.add_months(-months_step, eom) == start;
}

struct ScheduleGrid {
    std::vector<Date> dates;
    bool first_irregular{false};
    bool last_irregular{false};
};

ScheduleGrid build_explicit_grid(const BondInstrument& bond, int months_step) {
    const Date issue = bond.issue_date;
    const Date maturity = bond.maturity_date;
    const bool eom = bond.end_of_month;

    std::vector<Date> dates;
    bool first_irregular = false;
    bool last_irregular = false;

    if (bond.first_coupon_date.has_value() && bond.penultimate_coupon_date.has_value()) {
        const Date first_cpn = *bond.first_coupon_date;
        const Date penult_cpn = *bond.penultimate_coupon_date;

        std::vector<Date> middle;
        Date cur = penult_cpn;
        int64_t step = 0;
        while (cur > first_cpn) {
            middle.push_back(cur);
            ++step;
            cur = penult_cpn.add_months(-step * months_step, eom);
        }
        if (cur != first_cpn) {
            throw InvalidScheduleError(
                "first_coupon_date and penultimate_coupon_date do not align on a regular coupon grid");
        }
        middle.push_back(first_cpn);
        std::reverse(middle.begin(), middle.end());

        dates.push_back(issue);
        dates.insert(dates.end(), middle.begin(), middle.end());
        dates.push_back(maturity);

        first_irregular = !is_regular_step(issue, first_cpn, months_step, eom);
        last_irregular = !is_regular_step(penult_cpn, maturity, months_step, eom);
    } else if (bond.first_coupon_date.has_value()) {
        const Date first_cpn = *bond.first_coupon_date;
        std::vector<Date> backward;
        if (first_cpn == maturity) {
            dates = {issue, maturity};
            first_irregular = !is_regular_step(issue, maturity, months_step, eom);
        } else {
            Date cur = maturity;
            int64_t step = 0;
            while (cur > first_cpn) {
                backward.push_back(cur);
                ++step;
                cur = maturity.add_months(-step * months_step, eom);
            }
            if (cur != first_cpn) {
                throw InvalidScheduleError(
                    "first_coupon_date does not align with regular coupon dates from maturity_date");
            }
            backward.push_back(first_cpn);
            std::reverse(backward.begin(), backward.end());
            dates.push_back(issue);
            dates.insert(dates.end(), backward.begin(), backward.end());
            first_irregular = !is_regular_step(issue, first_cpn, months_step, eom);
        }
    } else {
        const Date penult_cpn = *bond.penultimate_coupon_date;
        std::vector<Date> forward;
        Date cur = issue;
        int64_t step = 0;
        while (cur < penult_cpn) {
            forward.push_back(cur);
            ++step;
            cur = issue.add_months(step * months_step, eom);
        }
        if (cur != penult_cpn) {
            throw InvalidScheduleError(
                "penultimate_coupon_date does not align with regular coupon dates from issue_date");
        }
        forward.push_back(penult_cpn);
        forward.push_back(maturity);
        dates = std::move(forward);
        last_irregular = !is_regular_step(penult_cpn, maturity, months_step, eom);
    }

    return ScheduleGrid{std::move(dates), first_irregular, last_irregular};
}

ScheduleGrid build_automatic_grid(const BondInstrument& bond, int months_step) {
    const Date issue = bond.issue_date;
    const Date maturity = bond.maturity_date;
    const bool eom = bond.end_of_month;

    ScheduleGrid grid;

    if (bond.stub_convention == StubConvention::ShortFront ||
        bond.stub_convention == StubConvention::LongFront) {
        std::vector<Date> backward;
        int64_t step = 0;
        Date cur = maturity;
        while (cur > issue) {
            backward.push_back(cur);
            ++step;
            cur = maturity.add_months(-step * months_step, eom);
        }

        if (cur == issue) {
            backward.push_back(issue);
            std::reverse(backward.begin(), backward.end());
            grid.dates = std::move(backward);
            grid.first_irregular = false;
        } else {
            // cur < issue: front stub exists between issue and backward.back()
            if (bond.stub_convention == StubConvention::LongFront && backward.size() > 1) {
                backward.pop_back();
            }
            backward.push_back(issue);
            std::reverse(backward.begin(), backward.end());
            grid.dates = std::move(backward);
            grid.first_irregular = true;
        }
    } else {
        std::vector<Date> forward;
        int64_t step = 0;
        Date cur = issue;
        while (cur < maturity) {
            forward.push_back(cur);
            ++step;
            cur = issue.add_months(step * months_step, eom);
        }

        if (cur == maturity) {
            forward.push_back(maturity);
            grid.dates = std::move(forward);
            grid.last_irregular = false;
        } else {
            // cur > maturity: back stub exists between forward.back() and maturity
            if (bond.stub_convention == StubConvention::LongBack && forward.size() > 1) {
                forward.pop_back();
            }
            forward.push_back(maturity);
            grid.dates = std::move(forward);
            grid.last_irregular = true;
        }
    }

    return grid;
}

}  // namespace

std::vector<CashFlowPeriod> CashFlowGenerator::generate(const BondInstrument& bond,
                                                        const HolidayCalendar& calendar,
                                                        RoundingMode rounding) {
    bond.validate();

    const Decimal redemption = bond.effective_redemption();
    if (bond.bond_type == BondType::ZeroCoupon) {
        const Date pay_date = calendar.adjust(bond.maturity_date, bond.business_day_convention);
        const Decimal yf = yubi::day_count::year_fraction(
            bond.issue_date, bond.maturity_date, bond.day_count, {}, rounding);

        return {CashFlowPeriod{
            .period_index = 1,
            .accrual_start = bond.issue_date,
            .accrual_end = bond.maturity_date,
            .payment_date = pay_date,
            .is_irregular = false,
            .is_back_stub = false,
            .year_fraction = yf,
            .coupon_amount = Decimal::zero(),
            .principal_amount = redemption,
            .total_amount = redemption,
        }};
    }

    const int months_step = months_per_period(bond.coupon_frequency);
    const ScheduleGrid grid =
        (bond.first_coupon_date.has_value() || bond.penultimate_coupon_date.has_value())
            ? build_explicit_grid(bond, months_step)
            : build_automatic_grid(bond, months_step);

    if (grid.dates.size() < 2) {
        throw InvalidScheduleError("Schedule generation produced fewer than 2 boundary dates");
    }

    std::vector<CashFlowPeriod> schedule;
    const std::size_t num_periods = grid.dates.size() - 1;
    schedule.reserve(num_periods);

    std::optional<Date> prev_payment_date;
    for (std::size_t i = 0; i < num_periods; ++i) {
        const Date& accrual_start = grid.dates[i];
        const Date& accrual_end = grid.dates[i + 1];
        if (accrual_start >= accrual_end) {
            throw InvalidScheduleError("Accrual dates must be strictly increasing");
        }

        const Date payment_date =
            calendar.adjust(accrual_end, bond.business_day_convention);
        if (prev_payment_date.has_value() && payment_date <= *prev_payment_date) {
            throw InvalidScheduleError(
                "Business-day adjustment caused duplicate or non-increasing payment dates");
        }
        prev_payment_date = payment_date;

        const bool is_first = (i == 0);
        const bool is_last = (i + 1 == num_periods);
        const bool is_irreg =
            (is_first && grid.first_irregular) || (is_last && grid.last_irregular);
        const bool is_back = (is_last && grid.last_irregular && !(is_first && grid.first_irregular));

        DayCountContext ctx;
        ctx.ref_start = accrual_start;
        ctx.ref_end = accrual_end;
        ctx.frequency = bond.coupon_frequency;
        ctx.end_of_month = bond.end_of_month;
        ctx.thirty_360_eom = bond.end_of_month;
        ctx.is_back_stub = is_back;

        const Decimal yf = yubi::day_count::year_fraction(
            accrual_start, accrual_end, bond.day_count, ctx, rounding);
        const Decimal coupon =
            bond.face_value.mul(bond.coupon_rate, rounding).mul(yf, rounding);
        const Decimal principal = is_last ? redemption : Decimal::zero();
        const Decimal total = coupon.add(principal);

        schedule.push_back(CashFlowPeriod{
            .period_index = i + 1,
            .accrual_start = accrual_start,
            .accrual_end = accrual_end,
            .payment_date = payment_date,
            .is_irregular = is_irreg,
            .is_back_stub = is_back,
            .year_fraction = yf,
            .coupon_amount = coupon,
            .principal_amount = principal,
            .total_amount = total,
        });
    }

    return schedule;
}

}  // namespace yubi::cashflow

