#include "pricing/decimal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <ostream>
#include <string>

namespace yubi::pricing {

namespace {

constexpr uint128_t kMaxPosMag = (uint128_t{1} << 127) - 1;
constexpr uint128_t kMaxNegMag = uint128_t{1} << 127;
constexpr uint64_t kUScale = static_cast<uint64_t>(Decimal::kScale);

constexpr uint128_t abs_u128(int128_t v) noexcept {
    if (v < 0) {
        return uint128_t{0} - static_cast<uint128_t>(v);
    }
    return static_cast<uint128_t>(v);
}

constexpr int128_t make_signed(uint128_t mag, bool is_neg) {
    if (mag == 0) {
        return 0;
    }
    if (is_neg) {
        if (mag > kMaxNegMag) {
            throw DecimalOverflowError("Decimal magnitude exceeds 128-bit negative limit");
        }
        return static_cast<int128_t>(uint128_t{0} - mag);
    }
    if (mag > kMaxPosMag) {
        throw DecimalOverflowError("Decimal magnitude exceeds 128-bit positive limit");
    }
    return static_cast<int128_t>(mag);
}

constexpr bool should_round_up(bool is_q_odd,
                               bool rem_nonzero,
                               int rem_cmp_half,
                               bool is_neg,
                               RoundingMode mode) noexcept {
    if (!rem_nonzero) {
        return false;
    }
    switch (mode) {
        case RoundingMode::Down:
            return false;
        case RoundingMode::Up:
            return true;
        case RoundingMode::Ceiling:
            return !is_neg;
        case RoundingMode::Floor:
            return is_neg;
        case RoundingMode::HalfUp:
            return rem_cmp_half >= 0;
        case RoundingMode::HalfDown:
            return rem_cmp_half > 0;
        case RoundingMode::HalfEven:
            return (rem_cmp_half > 0) || (rem_cmp_half == 0 && is_q_odd);
    }
    return false;
}

int128_t round_and_pack(uint128_t q,
                        uint128_t rem,
                        uint128_t divisor,
                        bool is_neg,
                        RoundingMode mode) {
    const bool rem_nonzero = (rem != 0);
    int rem_cmp_half = -1;
    if (rem_nonzero) {
        const uint128_t complement = divisor - rem;
        if (rem > complement) {
            rem_cmp_half = 1;
        } else if (rem == complement) {
            rem_cmp_half = 0;
        } else {
            rem_cmp_half = -1;
        }
    }

    const bool is_q_odd = (q & uint128_t{1}) != 0;
    if (should_round_up(is_q_odd, rem_nonzero, rem_cmp_half, is_neg, mode)) {
        if (q == ~uint128_t{0}) {
            throw DecimalOverflowError("Decimal overflow during rounding");
        }
        ++q;
    }

    return make_signed(q, is_neg);
}

constexpr std::array<uint64_t, 13> kPow10 = {
    1ULL,
    10ULL,
    100ULL,
    1'000ULL,
    10'000ULL,
    100'000ULL,
    1'000'000ULL,
    10'000'000ULL,
    100'000'000ULL,
    1'000'000'000ULL,
    10'000'000'000ULL,
    100'000'000'000ULL,
    1'000'000'000'000ULL,
};

std::string u128_to_string(uint128_t v) {
    if (v == 0) {
        return "0";
    }
    std::string out;
    while (v > 0) {
        out.push_back(static_cast<char>('0' + static_cast<unsigned>(v % 10)));
        v /= 10;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

}  // namespace

Decimal Decimal::from_int(int64_t value) {
    int128_t result = 0;
    if (__builtin_mul_overflow(static_cast<int128_t>(value),
                               static_cast<int128_t>(kScale),
                               &result)) {
        throw DecimalOverflowError("Integer conversion overflows Decimal");
    }
    return Decimal::from_scaled(result);
}

Decimal Decimal::from_string(std::string_view text, RoundingMode mode) {
    if (text.empty()) {
        throw DecimalParseError("Cannot parse empty string as Decimal");
    }

    std::size_t pos = 0;
    bool is_neg = false;
    if (text[pos] == '+') {
        ++pos;
    } else if (text[pos] == '-') {
        is_neg = true;
        ++pos;
    }

    if (pos >= text.size()) {
        throw DecimalParseError("Decimal string contains only a sign");
    }

    std::string digits;
    digits.reserve(text.size());
    bool seen_digit = false;
    bool seen_dot = false;
    int64_t frac_digits = 0;

    while (pos < text.size() && text[pos] != 'e' && text[pos] != 'E') {
        const char ch = text[pos];
        if (ch >= '0' && ch <= '9') {
            seen_digit = true;
            if (!digits.empty() || ch != '0') {
                digits.push_back(ch);
            }
            if (seen_dot) {
                ++frac_digits;
            }
        } else if (ch == '.') {
            if (seen_dot) {
                throw DecimalParseError("Multiple decimal points in Decimal string");
            }
            seen_dot = true;
        } else {
            throw DecimalParseError("Invalid character in Decimal string");
        }
        ++pos;
    }

    if (!seen_digit) {
        throw DecimalParseError("Decimal string has no digits in mantissa");
    }

    int128_t exp_val = 0;
    if (pos < text.size()) {
        // Consume 'e' or 'E'
        ++pos;
        if (pos >= text.size()) {
            throw DecimalParseError("Exponent indicator missing exponent digits");
        }
        bool exp_neg = false;
        if (text[pos] == '+') {
            ++pos;
        } else if (text[pos] == '-') {
            exp_neg = true;
            ++pos;
        }
        if (pos >= text.size()) {
            throw DecimalParseError("Exponent contains no digits");
        }
        constexpr int128_t kExpCap = 1'000'000;
        while (pos < text.size()) {
            const char ch = text[pos];
            if (ch < '0' || ch > '9') {
                throw DecimalParseError("Invalid character in Decimal exponent");
            }
            if (exp_val < kExpCap) {
                exp_val = exp_val * 10 + (ch - '0');
            }
            ++pos;
        }
        if (exp_neg) {
            exp_val = -exp_val;
        }
    }

    if (digits.empty()) {
        return Decimal::zero();
    }

    // Strip trailing zeros from significant digits while adjusting exponent.
    int64_t stripped_trailing = 0;
    while (!digits.empty() && digits.back() == '0') {
        digits.pop_back();
        ++stripped_trailing;
    }

    const int128_t shift = exp_val - static_cast<int128_t>(frac_digits) +
                           static_cast<int128_t>(stripped_trailing) +
                           static_cast<int128_t>(kScaleDigits);

    const uint128_t max_mag = is_neg ? kMaxNegMag : kMaxPosMag;

    if (shift >= 0) {
        // Every non-zero integer shifted left by >= 40 decimal digits exceeds 2^128.
        if (shift > 39) {
            throw DecimalOverflowError("Parsed Decimal exceeds 128-bit range");
        }
        uint128_t mag = 0;
        for (char ch : digits) {
            const unsigned d = static_cast<unsigned>(ch - '0');
            if (mag > (max_mag - d) / 10) {
                throw DecimalOverflowError("Parsed Decimal exceeds 128-bit range");
            }
            mag = mag * 10 + d;
        }
        for (int128_t i = 0; i < shift; ++i) {
            if (mag > max_mag / 10) {
                throw DecimalOverflowError("Parsed Decimal exceeds 128-bit range");
            }
            mag *= 10;
        }
        return Decimal::from_scaled(make_signed(mag, is_neg));
    }

    // shift < 0: drop k = -shift digits on the right with exact rounding.
    const int128_t k = -shift;
    const int128_t len = static_cast<int128_t>(digits.size());

    uint128_t q = 0;
    int rem_cmp_half = -1;
    // Trailing zeros were stripped from `digits`, so whenever k >= 1, remainder is non-zero.
    constexpr bool rem_nonzero = true;

    if (k > len) {
        q = 0;
        rem_cmp_half = -1;
    } else if (k == len) {
        q = 0;
        if (digits[0] < '5') {
            rem_cmp_half = -1;
        } else if (digits[0] > '5') {
            rem_cmp_half = 1;
        } else {
            rem_cmp_half = (len == 1) ? 0 : 1;
        }
    } else {
        const std::size_t q_len = static_cast<std::size_t>(len - k);
        for (std::size_t i = 0; i < q_len; ++i) {
            const unsigned d = static_cast<unsigned>(digits[i] - '0');
            if (q > (max_mag - d) / 10) {
                throw DecimalOverflowError("Parsed Decimal exceeds 128-bit range");
            }
            q = q * 10 + d;
        }
        const char first_rem = digits[q_len];
        if (first_rem < '5') {
            rem_cmp_half = -1;
        } else if (first_rem > '5') {
            rem_cmp_half = 1;
        } else {
            rem_cmp_half = (k == 1) ? 0 : 1;
        }
    }

    const bool is_q_odd = (q & uint128_t{1}) != 0;
    if (should_round_up(is_q_odd, rem_nonzero, rem_cmp_half, is_neg, mode)) {
        if (q >= max_mag) {
            throw DecimalOverflowError("Parsed Decimal overflows 128-bit range on rounding");
        }
        ++q;
    }
    return Decimal::from_scaled(make_signed(q, is_neg));
}

Decimal Decimal::abs() const {
    if (raw_ >= 0) {
        return *this;
    }
    return negate();
}

Decimal Decimal::negate() const {
    const uint128_t mag = abs_u128(raw_);
    if (raw_ < 0 && mag > kMaxPosMag) {
        throw DecimalOverflowError("Negating minimum Decimal overflows 128-bit signed integer");
    }
    return Decimal::from_scaled(-raw_);
}

Decimal Decimal::add(const Decimal& other) const {
    int128_t result = 0;
    if (__builtin_add_overflow(raw_, other.raw_, &result)) {
        throw DecimalOverflowError("Decimal addition overflow");
    }
    return Decimal::from_scaled(result);
}

Decimal Decimal::sub(const Decimal& other) const {
    int128_t result = 0;
    if (__builtin_sub_overflow(raw_, other.raw_, &result)) {
        throw DecimalOverflowError("Decimal subtraction overflow");
    }
    return Decimal::from_scaled(result);
}

Decimal Decimal::mul(const Decimal& other, RoundingMode mode) const {
    if (raw_ == 0 || other.raw_ == 0) {
        return Decimal::zero();
    }

    const bool is_neg = (raw_ < 0) != (other.raw_ < 0);
    const uint128_t ua = abs_u128(raw_);
    const uint128_t ub = abs_u128(other.raw_);

    const uint64_t a_lo = static_cast<uint64_t>(ua);
    const uint64_t a_hi = static_cast<uint64_t>(ua >> 64);
    const uint64_t b_lo = static_cast<uint64_t>(ub);
    const uint64_t b_hi = static_cast<uint64_t>(ub >> 64);

    // Exact 128x128 -> 256-bit unsigned product in 4 little-endian 64-bit limbs.
    std::array<uint64_t, 4> p{};
    const uint128_t t0 = static_cast<uint128_t>(a_lo) * b_lo;
    p[0] = static_cast<uint64_t>(t0);

    const uint128_t mid1 = static_cast<uint128_t>(a_lo) * b_hi + static_cast<uint64_t>(t0 >> 64);
    const uint128_t mid2 = static_cast<uint128_t>(a_hi) * b_lo + static_cast<uint64_t>(mid1);
    p[1] = static_cast<uint64_t>(mid2);

    const uint128_t carry = (mid1 >> 64) + (mid2 >> 64);
    const uint128_t top = static_cast<uint128_t>(a_hi) * b_hi + carry;
    p[2] = static_cast<uint64_t>(top);
    p[3] = static_cast<uint64_t>(top >> 64);

    // Divide 256-bit product by kUScale (10^12 < 2^40).
    std::array<uint64_t, 4> q_limbs{};
    uint128_t rem = 0;
    for (int i = 3; i >= 0; --i) {
        rem = (rem << 64) | p[static_cast<std::size_t>(i)];
        q_limbs[static_cast<std::size_t>(i)] = static_cast<uint64_t>(rem / kUScale);
        rem %= kUScale;
    }

    if (q_limbs[3] != 0 || q_limbs[2] != 0) {
        throw DecimalOverflowError("Decimal multiplication overflow");
    }

    const uint128_t q128 = (static_cast<uint128_t>(q_limbs[1]) << 64) | q_limbs[0];
    return Decimal::from_scaled(round_and_pack(q128, rem, kUScale, is_neg, mode));
}

Decimal Decimal::div(const Decimal& other, RoundingMode mode) const {
    if (other.raw_ == 0) {
        throw DecimalDivisionByZeroError("Decimal division by zero");
    }
    if (raw_ == 0) {
        return Decimal::zero();
    }

    const bool is_neg = (raw_ < 0) != (other.raw_ < 0);
    const uint128_t ua = abs_u128(raw_);
    const uint128_t ub = abs_u128(other.raw_);

    // Numerator N = ua * 10^12 (fits in 192 bits: 3 little-endian 64-bit limbs).
    const uint64_t a_lo = static_cast<uint64_t>(ua);
    const uint64_t a_hi = static_cast<uint64_t>(ua >> 64);

    const uint128_t t0 = static_cast<uint128_t>(a_lo) * kUScale;
    const uint128_t t1 = static_cast<uint128_t>(a_hi) * kUScale + (t0 >> 64);

    const std::array<uint64_t, 3> num = {
        static_cast<uint64_t>(t0),
        static_cast<uint64_t>(t1),
        static_cast<uint64_t>(t1 >> 64),
    };

    // Binary long division of 192-bit `num` by 128-bit `ub`.
    uint128_t rem = 0;
    uint128_t q128 = 0;

    int top_limb = 2;
    while (top_limb > 0 && num[static_cast<std::size_t>(top_limb)] == 0) {
        --top_limb;
    }
    const int total_bits = (top_limb + 1) * 64;

    for (int bit = total_bits - 1; bit >= 0; --bit) {
        const std::size_t limb_idx = static_cast<std::size_t>(bit / 64);
        const int bit_idx = bit % 64;
        const uint64_t next_bit = (num[limb_idx] >> bit_idx) & 1ULL;

        const bool top_bit = (rem >> 127) != 0;
        rem = (rem << 1) | next_bit;

        if (top_bit || rem >= ub) {
            rem -= ub;
            if (bit >= 128) {
                throw DecimalOverflowError("Decimal division overflow");
            }
            q128 |= (uint128_t{1} << bit);
        }
    }

    return Decimal::from_scaled(round_and_pack(q128, rem, ub, is_neg, mode));
}

Decimal Decimal::mul_int(int64_t factor) const {
    int128_t result = 0;
    if (__builtin_mul_overflow(raw_, static_cast<int128_t>(factor), &result)) {
        throw DecimalOverflowError("Decimal integer multiplication overflow");
    }
    return Decimal::from_scaled(result);
}

Decimal Decimal::div_int(int64_t divisor, RoundingMode mode) const {
    if (divisor == 0) {
        throw DecimalDivisionByZeroError("Decimal division by zero");
    }
    if (raw_ == 0) {
        return Decimal::zero();
    }
    const bool is_neg = (raw_ < 0) != (divisor < 0);
    const uint128_t ua = abs_u128(raw_);
    const uint128_t ud =
        (divisor < 0) ? (uint128_t{0} - static_cast<uint128_t>(static_cast<int128_t>(divisor)))
                      : static_cast<uint128_t>(divisor);

    const uint128_t q = ua / ud;
    const uint128_t rem = ua % ud;
    return Decimal::from_scaled(round_and_pack(q, rem, ud, is_neg, mode));
}

namespace {

Decimal pow_uint(Decimal base, uint64_t exp, RoundingMode mode) {
    Decimal result = Decimal::one();
    while (exp > 0) {
        if ((exp & 1ULL) != 0ULL) {
            result = result.mul(base, mode);
        }
        exp >>= 1U;
        if (exp > 0) {
            base = base.mul(base, mode);
        }
    }
    return result;
}

}  // namespace

Decimal Decimal::pow_int(int64_t exponent, RoundingMode mode) const {
    if (exponent == 0) {
        return Decimal::one();
    }

    if (exponent < 0) {
        if (raw_ == 0) {
            throw DecimalDivisionByZeroError("Zero raised to negative power");
        }
        const uint64_t pos_exp = static_cast<uint64_t>(0) - static_cast<uint64_t>(exponent);
        if (abs() >= Decimal::one()) {
            try {
                return Decimal::one().div(pow_uint(*this, pos_exp, mode), mode);
            } catch (const DecimalOverflowError&) {
                // Fall back to reciprocal-first for huge bases whose positive power overflows.
            }
        }
        return pow_uint(Decimal::one().div(*this, mode), pos_exp, mode);
    }

    return pow_uint(*this, static_cast<uint64_t>(exponent), mode);
}

Decimal Decimal::round(int decimals, RoundingMode mode) const {
    if (decimals < 0 || decimals > kScaleDigits) {
        throw DecimalError("Decimal::round requires decimals in [0, 12]");
    }
    if (decimals == kScaleDigits || raw_ == 0) {
        return *this;
    }

    const int drop_digits = kScaleDigits - decimals;
    const uint64_t factor = kPow10[static_cast<std::size_t>(drop_digits)];
    const bool is_neg = raw_ < 0;
    const uint128_t ua = abs_u128(raw_);

    const uint128_t q = ua / factor;
    const uint128_t rem = ua % factor;

    const bool rem_nonzero = (rem != 0);
    int rem_cmp_half = -1;
    if (rem_nonzero) {
        const uint128_t half = factor / 2;
        if (rem > half) {
            rem_cmp_half = 1;
        } else if (rem == half) {
            rem_cmp_half = 0;
        } else {
            rem_cmp_half = -1;
        }
    }

    uint128_t rounded_q = q;
    const bool is_q_odd = (q & uint128_t{1}) != 0;
    if (should_round_up(is_q_odd, rem_nonzero, rem_cmp_half, is_neg, mode)) {
        ++rounded_q;
    }

    // Multiplying rounded_q by factor cannot exceed kMaxNegMag unless rounded_q overflowed.
    const uint128_t max_mag = is_neg ? kMaxNegMag : kMaxPosMag;
    if (rounded_q > max_mag / factor) {
        throw DecimalOverflowError("Decimal overflow during rounding");
    }
    return Decimal::from_scaled(make_signed(rounded_q * factor, is_neg));
}

std::string Decimal::to_string(int decimals, RoundingMode mode) const {
    if (decimals < -1) {
        throw DecimalError("Decimal::to_string requires decimals >= -1");
    }

    Decimal value = *this;
    if (decimals >= 0 && decimals < kScaleDigits) {
        value = value.round(decimals, mode);
    }

    if (value.raw_ == 0) {
        if (decimals <= 0) {
            return "0";
        }
        return "0." + std::string(static_cast<std::size_t>(decimals), '0');
    }

    const bool is_neg = value.raw_ < 0;
    const uint128_t mag = abs_u128(value.raw_);
    const uint128_t int_part = mag / kUScale;
    const uint64_t frac_part = static_cast<uint64_t>(mag % kUScale);

    std::string out;
    if (is_neg) {
        out.push_back('-');
    }
    out += u128_to_string(int_part);

    if (decimals == 0) {
        return out;
    }

    std::string frac_str = std::to_string(frac_part);
    if (frac_str.size() < static_cast<std::size_t>(kScaleDigits)) {
        frac_str.insert(0, static_cast<std::size_t>(kScaleDigits) - frac_str.size(), '0');
    }

    if (decimals == -1) {
        while (!frac_str.empty() && frac_str.back() == '0') {
            frac_str.pop_back();
        }
        if (!frac_str.empty()) {
            out.push_back('.');
            out += frac_str;
        }
        return out;
    }

    out.push_back('.');
    if (decimals <= kScaleDigits) {
        out.append(frac_str, 0, static_cast<std::size_t>(decimals));
    } else {
        out += frac_str;
        out.append(static_cast<std::size_t>(decimals - kScaleDigits), '0');
    }
    return out;
}

double Decimal::to_double_approx() const noexcept {
    return static_cast<double>(raw_) / static_cast<double>(kScale);
}

std::ostream& operator<<(std::ostream& os, const Decimal& value) {
    return os << value.to_string();
}

}  // namespace yubi::pricing

