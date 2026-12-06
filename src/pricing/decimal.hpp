#pragma once

#include <compare>
#include <cstdint>
#include <iosfwd>
#include <stdexcept>
#include <string>
#include <string_view>

namespace yubi::pricing {

#if !defined(__SIZEOF_INT128__)
#error "This compiler does not support __int128, which is required for 128-bit fixed-point Decimal."
#endif

using int128_t = __int128;
using uint128_t = unsigned __int128;

/// Rounding strategies for fixed-point Decimal arithmetic and scaling.
enum class RoundingMode {
    HalfEven,  ///< Banker's rounding (round ties to nearest even digit)
    HalfUp,    ///< Round ties away from zero
    HalfDown,  ///< Round ties toward zero
    Up,        ///< Round away from zero
    Down,      ///< Round toward zero (truncate)
    Ceiling,   ///< Round toward +infinity
    Floor      ///< Round toward -infinity
};

class DecimalError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class DecimalOverflowError : public DecimalError {
public:
    using DecimalError::DecimalError;
};

class DecimalDivisionByZeroError : public DecimalError {
public:
    using DecimalError::DecimalError;
};

class DecimalParseError : public DecimalError {
public:
    using DecimalError::DecimalError;
};

/// Deterministic fixed-point decimal number using a scaled 128-bit signed integer.
/// Authoritative representation with fixed scale 10^12 (12 fractional decimal digits).
/// Deliberately omits implicit or explicit double constructors to avoid binary
/// floating-point contamination in financial calculations.
class Decimal {
public:
    static constexpr int kScaleDigits = 12;
    static constexpr int64_t kScale = 1'000'000'000'000LL;

    constexpr Decimal() noexcept = default;

    // Delete double conversions so floating-point cannot sneak into authoritative paths.
    Decimal(double) = delete;
    Decimal& operator=(double) = delete;

    static constexpr Decimal zero() noexcept { return Decimal{}; }
    static constexpr Decimal one() noexcept { return Decimal::from_scaled(kScale); }

    static Decimal from_int(int64_t value);
    static constexpr Decimal from_scaled(int128_t raw_scaled) noexcept {
        Decimal d;
        d.raw_ = raw_scaled;
        return d;
    }

    /// Parses decimal or scientific-notation strings (e.g., "-1234.56", "2.5e-4").
    /// Rejects whitespace, NaN/Inf, and malformed tokens. Rounds digits past 10^-12.
    static Decimal from_string(std::string_view text,
                               RoundingMode mode = RoundingMode::HalfEven);

    [[nodiscard]] constexpr int128_t raw() const noexcept { return raw_; }
    [[nodiscard]] constexpr bool is_zero() const noexcept { return raw_ == 0; }
    [[nodiscard]] constexpr bool is_negative() const noexcept { return raw_ < 0; }
    [[nodiscard]] constexpr bool is_positive() const noexcept { return raw_ > 0; }
    [[nodiscard]] constexpr int sign() const noexcept {
        return (raw_ > 0) ? 1 : ((raw_ < 0) ? -1 : 0);
    }

    [[nodiscard]] Decimal abs() const;
    [[nodiscard]] Decimal negate() const;

    [[nodiscard]] Decimal add(const Decimal& other) const;
    [[nodiscard]] Decimal sub(const Decimal& other) const;
    [[nodiscard]] Decimal mul(const Decimal& other,
                              RoundingMode mode = RoundingMode::HalfEven) const;
    [[nodiscard]] Decimal div(const Decimal& other,
                              RoundingMode mode = RoundingMode::HalfEven) const;

    /// Multiplies by an integer without intermediate scaling loss when exact.
    [[nodiscard]] Decimal mul_int(int64_t factor) const;

    /// Divides by an integer with exact rounding.
    [[nodiscard]] Decimal div_int(int64_t divisor,
                                  RoundingMode mode = RoundingMode::HalfEven) const;

    /// Raises this Decimal to an integer power (supports negative exponents via 1/x).
    [[nodiscard]] Decimal pow_int(int64_t exponent,
                                  RoundingMode mode = RoundingMode::HalfEven) const;

    /// Rounds to `decimals` fractional places (must be in [0, 12]).
    [[nodiscard]] Decimal round(int decimals,
                                RoundingMode mode = RoundingMode::HalfEven) const;

    /// Formats the Decimal as a string.
    /// When `decimals < 0`, trims trailing fractional zeros (e.g. "100.25", "42").
    /// When `decimals >= 0`, outputs exactly `decimals` fractional places (rounding if < 12).
    [[nodiscard]] std::string to_string(int decimals = -1,
                                        RoundingMode mode = RoundingMode::HalfEven) const;

    /// Non-authoritative conversion strictly for diagnostics or charting display.
    [[nodiscard]] double to_double_approx() const noexcept;

    [[nodiscard]] Decimal operator+() const noexcept { return *this; }
    [[nodiscard]] Decimal operator-() const { return negate(); }

    [[nodiscard]] Decimal operator+(const Decimal& rhs) const { return add(rhs); }
    [[nodiscard]] Decimal operator-(const Decimal& rhs) const { return sub(rhs); }
    [[nodiscard]] Decimal operator*(const Decimal& rhs) const { return mul(rhs); }
    [[nodiscard]] Decimal operator/(const Decimal& rhs) const { return div(rhs); }

    Decimal& operator+=(const Decimal& rhs) {
        *this = add(rhs);
        return *this;
    }
    Decimal& operator-=(const Decimal& rhs) {
        *this = sub(rhs);
        return *this;
    }
    Decimal& operator*=(const Decimal& rhs) {
        *this = mul(rhs);
        return *this;
    }
    Decimal& operator/=(const Decimal& rhs) {
        *this = div(rhs);
        return *this;
    }

    friend constexpr bool operator==(const Decimal& lhs, const Decimal& rhs) noexcept {
        return lhs.raw_ == rhs.raw_;
    }
    friend constexpr std::strong_ordering operator<=>(const Decimal& lhs,
                                                      const Decimal& rhs) noexcept {
        return lhs.raw_ <=> rhs.raw_;
    }

    friend std::ostream& operator<<(std::ostream& os, const Decimal& value);

private:
    int128_t raw_{0};
};

}  // namespace yubi::pricing

