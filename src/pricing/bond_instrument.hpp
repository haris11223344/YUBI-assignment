#pragma once

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "day_count/calendar.hpp"
#include "day_count/date.hpp"
#include "day_count/day_count.hpp"
#include "pricing/decimal.hpp"

namespace yubi::pricing {

enum class BondType {
    FixedRate,
    ZeroCoupon
};

enum class CompoundingConvention {
    Annual = 1,
    Semiannual = 2,
    Quarterly = 4,
    Monthly = 12,
    Continuous = 0,
    Simple = -1
};

enum class StubConvention {
    ShortFront,
    LongFront,
    ShortBack,
    LongBack
};

class InvalidBondTermSheetError : public std::invalid_argument {
public:
    using std::invalid_argument::invalid_argument;
};

[[nodiscard]] std::string_view to_string(BondType type) noexcept;
[[nodiscard]] BondType parse_bond_type(std::string_view name);

[[nodiscard]] std::string_view to_string(yubi::day_count::CouponFrequency freq) noexcept;
[[nodiscard]] yubi::day_count::CouponFrequency parse_coupon_frequency(std::string_view name);

[[nodiscard]] std::string_view to_string(CompoundingConvention comp) noexcept;
[[nodiscard]] CompoundingConvention parse_compounding_convention(std::string_view name);

[[nodiscard]] std::string_view to_string(StubConvention stub) noexcept;
[[nodiscard]] StubConvention parse_stub_convention(std::string_view name);

/// Authoritative financial instrument definition and term-sheet conventions.
struct BondInstrument {
    std::string id;
    BondType bond_type{BondType::FixedRate};
    Decimal face_value{Decimal::from_int(1000)};
    Decimal coupon_rate{Decimal::zero()};
    std::optional<Decimal> redemption_value{};  ///< Defaults to face_value if unset
    yubi::day_count::Date issue_date{yubi::day_count::Date::from_ymd(2024, 1, 1)};
    yubi::day_count::Date maturity_date{yubi::day_count::Date::from_ymd(2025, 1, 1)};
    std::optional<yubi::day_count::Date> pricing_date{};
    yubi::day_count::CouponFrequency coupon_frequency{
        yubi::day_count::CouponFrequency::Semiannual};
    yubi::day_count::DayCountConvention day_count{
        yubi::day_count::DayCountConvention::ActActICMA};
    yubi::day_count::BusinessDayConvention business_day_convention{
        yubi::day_count::BusinessDayConvention::Following};
    CompoundingConvention compounding{CompoundingConvention::Semiannual};
    bool end_of_month{false};
    StubConvention stub_convention{StubConvention::ShortFront};
    std::optional<yubi::day_count::Date> first_coupon_date{};
    std::optional<yubi::day_count::Date> penultimate_coupon_date{};
    std::string currency{"USD"};
    std::string calendar_name{"WEEKENDS_ONLY"};

    [[nodiscard]] Decimal effective_redemption() const noexcept {
        return redemption_value.value_or(face_value);
    }

    /// Validates all term-sheet invariants; throws InvalidBondTermSheetError on failure.
    void validate() const;

    /// Canonical deterministic representation of terms (excluding mutable pricing_date).
    [[nodiscard]] std::string canonical_terms_string() const;
};

}  // namespace yubi::pricing

