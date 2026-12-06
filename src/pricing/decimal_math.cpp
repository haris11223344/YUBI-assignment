#include "pricing/decimal_math.hpp"

#include <cmath>
#include <cstdint>
#include <limits>

namespace yubi::pricing {

namespace {

// Internal fixed-point scale 10^18 for transcendental series (fits 10^36 < INT128_MAX).
constexpr int128_t kHiScale = 1'000'000'000'000'000'000LL;  // 10^18
constexpr int64_t kDownScale = 1'000'000LL;                   // 10^18 / 10^12 = 10^6

// High-precision constants scaled by 10^18:
// ln(2) = 0.693147180559945309417...
constexpr int128_t kLn2Hi = 693'147'180'559'945'309LL;
// sqrt(2) = 1.41421356237309504880...
constexpr uint128_t kSqrt2Hi = 1'414'213'562'373'095'049ULL;
// sqrt(0.5) = 0.70710678118654752440...
constexpr uint128_t kSqrtHalfHi = 707'106'781'186'547'524ULL;

constexpr uint128_t abs_u128_local(int128_t v) noexcept {
    return (v < 0) ? (uint128_t{0} - static_cast<uint128_t>(v)) : static_cast<uint128_t>(v);
}

int128_t mul_hi18(int128_t a, int128_t b) {
    // Callers only pass bounded values |a|, |b| <= 10 * 10^18, so |a*b| <= 10^38.
    // To stay completely overflow-proof even up to ~10^20 * 10^18, decompose via 64-bit limbs.
    const bool neg = (a < 0) != (b < 0);
    const uint128_t ua = abs_u128_local(a);
    const uint128_t ub = abs_u128_local(b);

    const uint64_t a_lo = static_cast<uint64_t>(ua);
    const uint64_t a_hi = static_cast<uint64_t>(ua >> 64);
    const uint64_t b_lo = static_cast<uint64_t>(ub);
    const uint64_t b_hi = static_cast<uint64_t>(ub >> 64);

    uint64_t p[4]{};
    const uint128_t t0 = static_cast<uint128_t>(a_lo) * b_lo;
    p[0] = static_cast<uint64_t>(t0);
    const uint128_t mid1 = static_cast<uint128_t>(a_lo) * b_hi + static_cast<uint64_t>(t0 >> 64);
    const uint128_t mid2 = static_cast<uint128_t>(a_hi) * b_lo + static_cast<uint64_t>(mid1);
    p[1] = static_cast<uint64_t>(mid2);
    const uint128_t top = static_cast<uint128_t>(a_hi) * b_hi + (mid1 >> 64) + (mid2 >> 64);
    p[2] = static_cast<uint64_t>(top);
    p[3] = static_cast<uint64_t>(top >> 64);

    constexpr uint64_t d = static_cast<uint64_t>(kHiScale);
    uint128_t rem = 0;
    uint64_t q[4]{};
    for (int i = 3; i >= 0; --i) {
        rem = (rem << 64) | p[static_cast<std::size_t>(i)];
        q[static_cast<std::size_t>(i)] = static_cast<uint64_t>(rem / d);
        rem %= d;
    }
    if (q[3] != 0 || q[2] != 0) {
        throw DecimalOverflowError("Internal 18-digit fixed-point multiplication overflow");
    }
    uint128_t mag = (static_cast<uint128_t>(q[1]) << 64) | q[0];
    if (rem >= d - rem) {
        ++mag;
    }
    return neg ? -static_cast<int128_t>(mag) : static_cast<int128_t>(mag);
}

Decimal round_hi18_to_decimal(int128_t v_hi, RoundingMode mode) {
    if (v_hi == 0) {
        return Decimal::zero();
    }
    const bool is_neg = v_hi < 0;
    const uint128_t mag = abs_u128_local(v_hi);
    uint128_t q = mag / static_cast<uint64_t>(kDownScale);
    const uint64_t rem = static_cast<uint64_t>(mag % static_cast<uint64_t>(kDownScale));

    bool round_up = false;
    if (rem != 0) {
        constexpr uint64_t half = static_cast<uint64_t>(kDownScale) / 2ULL;
        switch (mode) {
            case RoundingMode::Down:
                round_up = false;
                break;
            case RoundingMode::Up:
                round_up = true;
                break;
            case RoundingMode::Ceiling:
                round_up = !is_neg;
                break;
            case RoundingMode::Floor:
                round_up = is_neg;
                break;
            case RoundingMode::HalfUp:
                round_up = (rem >= half);
                break;
            case RoundingMode::HalfDown:
                round_up = (rem > half);
                break;
            case RoundingMode::HalfEven:
                round_up = (rem > half) || (rem == half && ((q & uint128_t{1}) != 0));
                break;
        }
    }
    if (round_up) {
        ++q;
    }

    constexpr uint128_t kMaxPos = (uint128_t{1} << 127) - 1;
    constexpr uint128_t kMaxNeg = uint128_t{1} << 127;
    if ((is_neg && q > kMaxNeg) || (!is_neg && q > kMaxPos)) {
        throw DecimalOverflowError("Decimal overflow converting internal 18-digit value");
    }
    if (q == 0) {
        return Decimal::zero();
    }
    return Decimal::from_scaled(is_neg ? static_cast<int128_t>(uint128_t{0} - q)
                                       : static_cast<int128_t>(q));
}

}  // namespace

Decimal decimal_exp(const Decimal& x, RoundingMode mode) {
    if (x.is_zero()) {
        return Decimal::one();
    }

    // e^61 > 3.1e26 > Decimal max (~1.7e26)
    if (x > Decimal::from_int(61)) {
        throw DecimalOverflowError("decimal_exp argument overflows Decimal range");
    }
    // e^-30 < 1e-13 < 0.5 * 10^-12
    if (x < Decimal::from_int(-30)) {
        if (mode == RoundingMode::Up || mode == RoundingMode::Ceiling) {
            return Decimal::from_scaled(1);
        }
        return Decimal::zero();
    }

    const int128_t x_hi = x.raw() * kDownScale;
    // Nearest integer k such that r = x_hi - k * kLn2Hi has |r| <= kLn2Hi / 2.
    int64_t k = 0;
    if (x_hi >= 0) {
        k = static_cast<int64_t>((x_hi + kLn2Hi / 2) / kLn2Hi);
    } else {
        k = -static_cast<int64_t>(((-x_hi) + kLn2Hi / 2) / kLn2Hi);
    }

    const int128_t r = x_hi - static_cast<int128_t>(k) * kLn2Hi;

    // Taylor series sum_{n=0}^{22} r^n / n! at scale 10^18
    int128_t term = kHiScale;
    int128_t sum = kHiScale;
    for (int n = 1; n <= 22; ++n) {
        term = mul_hi18(term, r) / n;
        sum += term;
        if (term == 0) {
            break;
        }
    }

    // Multiply by 2^k cleanly in 128-bit unsigned arithmetic with overflow checking.
    uint128_t mag = static_cast<uint128_t>(sum);
    if (k > 0) {
        constexpr uint128_t kMaxSafe = ((uint128_t{1} << 127) - 1);
        for (int64_t i = 0; i < k; ++i) {
            if (mag > kMaxSafe / 2) {
                throw DecimalOverflowError("decimal_exp result overflows Decimal");
            }
            mag <<= 1;
        }
        // Divide by kDownScale with rounding
        return round_hi18_to_decimal(static_cast<int128_t>(mag), mode);
    } else if (k < 0) {
        const int64_t neg_k = -k;
        // Shift right by neg_k while preserving exact rounding via remainder tracking
        if (neg_k >= 128) {
            return (mode == RoundingMode::Up || mode == RoundingMode::Ceiling)
                       ? Decimal::from_scaled(1)
                       : Decimal::zero();
        }
        // Perform division by (2^neg_k * 10^6) cleanly in 2 steps or directly if neg_k < 64
        const uint128_t shifted_rem =
            mag & ((uint128_t{1} << static_cast<unsigned>(neg_k)) - 1);
        uint128_t q_hi = mag >> static_cast<unsigned>(neg_k);
        const uint128_t half_pow2 = uint128_t{1} << static_cast<unsigned>(neg_k - 1);
        if (shifted_rem > half_pow2 || (shifted_rem == half_pow2 && ((q_hi & 1U) != 0U))) {
            ++q_hi;
        }
        return round_hi18_to_decimal(static_cast<int128_t>(q_hi), mode);
    }

    return round_hi18_to_decimal(static_cast<int128_t>(mag), mode);
}

Decimal decimal_ln(const Decimal& x, RoundingMode mode) {
    if (!x.is_positive()) {
        throw DecimalError("decimal_ln requires a strictly positive argument");
    }
    if (x == Decimal::one()) {
        return Decimal::zero();
    }

    uint128_t raw12 = static_cast<uint128_t>(x.raw());
    int64_t k = 0;

    // If raw12 is very large (> 10^31), shift down by powers of 2 before promoting to 10^18.
    constexpr uint128_t kPromoteLimit = uint128_t{1} << 100;
    while (raw12 > kPromoteLimit) {
        raw12 >>= 1;
        ++k;
    }

    uint128_t m = raw12 * static_cast<uint64_t>(kDownScale);
    while (m > kSqrt2Hi) {
        m >>= 1;
        ++k;
    }
    while (m < kSqrtHalfHi) {
        m <<= 1;
        --k;
    }

    // u = (m - 1) / (m + 1) scaled by 10^18; |u| <= 0.1716
    const int128_t num = static_cast<int128_t>(m) - kHiScale;
    const int128_t den = static_cast<int128_t>(m) + kHiScale;
    // num * 10^18 / den (bounded: |num| < 0.42 * 10^18 -> |num * 10^18| < 0.42 * 10^36 < INT128_MAX)
    const int128_t u = (num * kHiScale) / den;
    const int128_t u2 = mul_hi18(u, u);

    int128_t u_pow = u;
    int128_t series = 0;
    for (int j = 0; j < 13; ++j) {
        const int denom = 2 * j + 1;
        series += u_pow / denom;
        u_pow = mul_hi18(u_pow, u2);
        if (u_pow == 0) {
            break;
        }
    }

    const int128_t ln_m = 2 * series;
    const int128_t result_hi = ln_m + static_cast<int128_t>(k) * kLn2Hi;
    return round_hi18_to_decimal(result_hi, mode);
}

Decimal decimal_pow(const Decimal& base, const Decimal& exponent, RoundingMode mode) {
    if (exponent.is_zero()) {
        return Decimal::one();
    }
    if ((exponent.raw() % Decimal::kScale) == 0) {
        const int128_t whole = exponent.raw() / Decimal::kScale;
        if (whole < std::numeric_limits<int64_t>::min() ||
            whole > std::numeric_limits<int64_t>::max()) {
            throw DecimalOverflowError("Integer exponent exceeds int64_t range");
        }
        return base.pow_int(static_cast<int64_t>(whole), mode);
    }
    if (!base.is_positive()) {
        throw DecimalError("decimal_pow with fractional exponent requires base > 0");
    }
    if (base == Decimal::one()) {
        return Decimal::one();
    }
    const Decimal log_base = decimal_ln(base, mode);
    return decimal_exp(exponent.mul(log_base, mode), mode);
}

}  // namespace yubi::pricing
