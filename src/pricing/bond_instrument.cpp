#include "pricing/bond_instrument.hpp"

#include <sstream>

namespace yubi::pricing {

using yubi::day_count::CouponFrequency;
using yubi::day_count::DayCountConvention;

std::string_view to_string(BondType type) noexcept {
    switch (type) {
        case BondType::FixedRate:
            return "FixedRate";
        case BondType::ZeroCoupon:
            return "ZeroCoupon";
    }
    return "UNKNOWN";
}

BondType parse_bond_type(std::string_view name) {
    if (name == "FixedRate" || name == "FIXED_RATE" || name == "fixed_rate") {
        return BondType::FixedRate;
    }
    if (name == "ZeroCoupon" || name == "ZERO_COUPON" || name == "zero_coupon") {
        return BondType::ZeroCoupon;
    }
    throw InvalidBondTermSheetError("Unsupported bond type");
}

std::string_view to_string(CouponFrequency freq) noexcept {
    switch (freq) {
        case CouponFrequency::Zero:
            return "Zero";
        case CouponFrequency::Annual:
            return "Annual";
        case CouponFrequency::Semiannual:
            return "Semiannual";
        case CouponFrequency::Quarterly:
            return "Quarterly";
        case CouponFrequency::Monthly:
            return "Monthly";
    }
    return "UNKNOWN";
}

CouponFrequency parse_coupon_frequency(std::string_view name) {
    if (name == "Zero" || name == "ZERO" || name == "None" || name == "NONE") {
        return CouponFrequency::Zero;
    }
    if (name == "Annual" || name == "ANNUAL") {
        return CouponFrequency::Annual;
    }
    if (name == "Semiannual" || name == "SemiAnnual" || name == "SEMIANNUAL") {
        return CouponFrequency::Semiannual;
    }
    if (name == "Quarterly" || name == "QUARTERLY") {
        return CouponFrequency::Quarterly;
    }
    if (name == "Monthly" || name == "MONTHLY") {
        return CouponFrequency::Monthly;
    }
    throw InvalidBondTermSheetError("Unsupported coupon frequency");
}

std::string_view to_string(CompoundingConvention comp) noexcept {
    switch (comp) {
        case CompoundingConvention::Annual:
            return "Annual";
        case CompoundingConvention::Semiannual:
            return "Semiannual";
        case CompoundingConvention::Quarterly:
            return "Quarterly";
        case CompoundingConvention::Monthly:
            return "Monthly";
        case CompoundingConvention::Continuous:
            return "Continuous";
        case CompoundingConvention::Simple:
            return "Simple";
    }
    return "UNKNOWN";
}

CompoundingConvention parse_compounding_convention(std::string_view name) {
    if (name == "Annual" || name == "ANNUAL") {
        return CompoundingConvention::Annual;
    }
    if (name == "Semiannual" || name == "SemiAnnual" || name == "SEMIANNUAL") {
        return CompoundingConvention::Semiannual;
    }
    if (name == "Quarterly" || name == "QUARTERLY") {
        return CompoundingConvention::Quarterly;
    }
    if (name == "Monthly" || name == "MONTHLY") {
        return CompoundingConvention::Monthly;
    }
    if (name == "Continuous" || name == "CONTINUOUS") {
        return CompoundingConvention::Continuous;
    }
    if (name == "Simple" || name == "SIMPLE") {
        return CompoundingConvention::Simple;
    }
    throw InvalidBondTermSheetError("Unsupported compounding convention");
}

std::string_view to_string(StubConvention stub) noexcept {
    switch (stub) {
        case StubConvention::ShortFront:
            return "ShortFront";
        case StubConvention::LongFront:
            return "LongFront";
        case StubConvention::ShortBack:
            return "ShortBack";
        case StubConvention::LongBack:
            return "LongBack";
    }
    return "UNKNOWN";
}

StubConvention parse_stub_convention(std::string_view name) {
    if (name == "ShortFront" || name == "SHORT_FRONT") {
        return StubConvention::ShortFront;
    }
    if (name == "LongFront" || name == "LONG_FRONT") {
        return StubConvention::LongFront;
    }
    if (name == "ShortBack" || name == "SHORT_BACK") {
        return StubConvention::ShortBack;
    }
    if (name == "LongBack" || name == "LONG_BACK") {
        return StubConvention::LongBack;
    }
    throw InvalidBondTermSheetError("Unsupported stub convention");
}

void BondInstrument::validate() const {
    if (id.empty()) {
        throw InvalidBondTermSheetError("Bond id cannot be empty");
    }
    if (!face_value.is_positive()) {
        throw InvalidBondTermSheetError("Face value must be strictly positive");
    }
    if (coupon_rate.is_negative()) {
        throw InvalidBondTermSheetError("Coupon rate cannot be negative");
    }
    if (!effective_redemption().is_positive()) {
        throw InvalidBondTermSheetError("Redemption value must be strictly positive");
    }
    if (maturity_date <= issue_date) {
        throw InvalidBondTermSheetError("Maturity date must be strictly after issue date");
    }
    if (pricing_date.has_value() && *pricing_date < issue_date) {
        throw InvalidBondTermSheetError("Pricing date cannot precede issue date");
    }

    if (bond_type == BondType::ZeroCoupon) {
        if (coupon_frequency != CouponFrequency::Zero) {
            throw InvalidBondTermSheetError(
                "Zero-coupon bond must use CouponFrequency::Zero");
        }
        if (!coupon_rate.is_zero()) {
            throw InvalidBondTermSheetError("Zero-coupon bond must have coupon_rate == 0");
        }
        if (day_count == DayCountConvention::ActActICMA) {
            throw InvalidBondTermSheetError(
                "Zero-coupon bond cannot use ACT/ACT (ICMA) without a coupon frequency");
        }
        if (first_coupon_date.has_value() || penultimate_coupon_date.has_value()) {
            throw InvalidBondTermSheetError(
                "Zero-coupon bond cannot specify coupon stub dates");
        }
    } else {
        if (coupon_frequency == CouponFrequency::Zero) {
            throw InvalidBondTermSheetError(
                "Fixed-rate bond must specify a positive coupon frequency");
        }
    }

    if (first_coupon_date.has_value()) {
        if (*first_coupon_date <= issue_date || *first_coupon_date > maturity_date) {
            throw InvalidBondTermSheetError(
                "first_coupon_date must satisfy issue_date < first_coupon_date <= maturity_date");
        }
    }
    if (penultimate_coupon_date.has_value()) {
        if (*penultimate_coupon_date < issue_date ||
            *penultimate_coupon_date >= maturity_date) {
            throw InvalidBondTermSheetError(
                "penultimate_coupon_date must satisfy issue_date <= penultimate_coupon_date < maturity_date");
        }
    }
    if (first_coupon_date.has_value() && penultimate_coupon_date.has_value()) {
        if (*first_coupon_date > *penultimate_coupon_date) {
            throw InvalidBondTermSheetError(
                "first_coupon_date cannot be after penultimate_coupon_date");
        }
    }

    if (currency.size() != 3) {
        throw InvalidBondTermSheetError("Currency must be a 3-letter ISO-4217 code");
    }
    for (char ch : currency) {
        if (ch < 'A' || ch > 'Z') {
            throw InvalidBondTermSheetError("Currency must consist of 3 uppercase ASCII letters");
        }
    }
    if (calendar_name.empty()) {
        throw InvalidBondTermSheetError("calendar_name cannot be empty");
    }
}

std::string BondInstrument::canonical_terms_string() const {
    std::ostringstream oss;
    oss << id << "|" << to_string(bond_type) << "|" << face_value.to_string() << "|"
        << coupon_rate.to_string() << "|" << effective_redemption().to_string() << "|"
        << issue_date.to_iso_string() << "|" << maturity_date.to_iso_string() << "|"
        << to_string(coupon_frequency) << "|" << yubi::day_count::to_string(day_count) << "|"
        << yubi::day_count::to_string(business_day_convention) << "|"
        << to_string(compounding) << "|" << (end_of_month ? "EOM" : "NOEOM") << "|"
        << to_string(stub_convention) << "|"
        << (first_coupon_date ? first_coupon_date->to_iso_string() : "") << "|"
        << (penultimate_coupon_date ? penultimate_coupon_date->to_iso_string() : "") << "|"
        << currency << "|" << calendar_name;
    return oss.str();
}

}  // namespace yubi::pricing

