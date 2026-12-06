#pragma once

#include "pricing/decimal.hpp"

namespace yubi::pricing {

/// Deterministic fixed-point exponential exp(x) without binary floating point.
[[nodiscard]] Decimal decimal_exp(const Decimal& x,
                                  RoundingMode mode = RoundingMode::HalfEven);

/// Deterministic fixed-point natural logarithm ln(x) for x > 0 without binary floating point.
[[nodiscard]] Decimal decimal_ln(const Decimal& x,
                                 RoundingMode mode = RoundingMode::HalfEven);

/// Deterministic fixed-point power base^exponent.
/// Uses exact integer exponentiation when `exponent` is integral; otherwise exp(exponent * ln(base)).
[[nodiscard]] Decimal decimal_pow(const Decimal& base,
                                  const Decimal& exponent,
                                  RoundingMode mode = RoundingMode::HalfEven);

}  // namespace yubi::pricing

