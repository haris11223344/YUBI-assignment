#include <gtest/gtest.h>

#include <boost/multiprecision/cpp_dec_float.hpp>
#include <limits>
#include <string>

#include "pricing/decimal.hpp"

namespace {

using boost::multiprecision::cpp_dec_float_50;
using yubi::pricing::Decimal;
using yubi::pricing::DecimalDivisionByZeroError;
using yubi::pricing::DecimalError;
using yubi::pricing::DecimalOverflowError;
using yubi::pricing::DecimalParseError;
using yubi::pricing::RoundingMode;

TEST(DecimalTest, ZeroOneAndFromInt) {
    EXPECT_EQ(Decimal::zero().raw(), 0);
    EXPECT_TRUE(Decimal::zero().is_zero());
    EXPECT_FALSE(Decimal::zero().is_positive());
    EXPECT_FALSE(Decimal::zero().is_negative());
    EXPECT_EQ(Decimal::zero().sign(), 0);
    EXPECT_EQ(Decimal::zero().to_string(), "0");

    EXPECT_EQ(Decimal::one().to_string(), "1");
    EXPECT_EQ(Decimal::from_int(42).to_string(), "42");
    EXPECT_EQ(Decimal::from_int(-42).to_string(), "-42");
    EXPECT_EQ(Decimal::from_int(-42).sign(), -1);
    EXPECT_EQ(Decimal::from_int(42).sign(), 1);
    EXPECT_EQ(Decimal::from_int(-42).abs(), Decimal::from_int(42));
}

TEST(DecimalTest, ExactBase10ArithmeticAvoidsBinaryFloatError) {
    const Decimal a = Decimal::from_string("0.1");
    const Decimal b = Decimal::from_string("0.2");
    const Decimal c = Decimal::from_string("0.3");
    EXPECT_EQ(a + b, c);
    EXPECT_EQ((a + b).to_string(), "0.3");

    const Decimal face = Decimal::from_string("1000.00");
    const Decimal rate = Decimal::from_string("0.0575");
    EXPECT_EQ((face * rate).to_string(), "57.5");
}

TEST(DecimalTest, ParseStringsAndScientificNotation) {
    EXPECT_EQ(Decimal::from_string("+123.4500").to_string(), "123.45");
    EXPECT_EQ(Decimal::from_string("-0.000000000001").to_string(), "-0.000000000001");
    EXPECT_EQ(Decimal::from_string("2.5e-4").to_string(), "0.00025");
    EXPECT_EQ(Decimal::from_string("1.25E+6").to_string(), "1250000");
    EXPECT_EQ(Decimal::from_string("-3.5e-12", RoundingMode::HalfUp).to_string(), "-0.000000000004");
    EXPECT_EQ(Decimal::from_string("0.0000000000000").to_string(), "0");
    EXPECT_EQ(Decimal::from_string("-0.0").to_string(), "0");
    EXPECT_EQ(Decimal::from_string("0e1000").to_string(), "0");
    EXPECT_EQ(Decimal::from_string("1e-30").to_string(), "0");
    EXPECT_EQ(Decimal::from_string("1e-30", RoundingMode::Up).to_string(), "0.000000000001");
}

TEST(DecimalTest, ParseStringRejectsInvalidInputs) {
    EXPECT_THROW((void)Decimal::from_string(""), DecimalParseError);
    EXPECT_THROW((void)Decimal::from_string("+"), DecimalParseError);
    EXPECT_THROW((void)Decimal::from_string("-"), DecimalParseError);
    EXPECT_THROW((void)Decimal::from_string("."), DecimalParseError);
    EXPECT_THROW((void)Decimal::from_string("+."), DecimalParseError);
    EXPECT_THROW((void)Decimal::from_string("1.2.3"), DecimalParseError);
    EXPECT_THROW((void)Decimal::from_string(" 1.0"), DecimalParseError);
    EXPECT_THROW((void)Decimal::from_string("1.0 "), DecimalParseError);
    EXPECT_THROW((void)Decimal::from_string("NaN"), DecimalParseError);
    EXPECT_THROW((void)Decimal::from_string("Inf"), DecimalParseError);
    EXPECT_THROW((void)Decimal::from_string("1e"), DecimalParseError);
    EXPECT_THROW((void)Decimal::from_string("1e+"), DecimalParseError);
    EXPECT_THROW((void)Decimal::from_string("12abc"), DecimalParseError);
}

TEST(DecimalTest, AllSevenRoundingModesOnTiesAndNonTies) {
    // Ties at 13th fractional digit (half of 10^-12)
    EXPECT_EQ(Decimal::from_string("0.0000000000005", RoundingMode::HalfEven).to_string(), "0");
    EXPECT_EQ(Decimal::from_string("0.0000000000015", RoundingMode::HalfEven).to_string(),
              "0.000000000002");
    EXPECT_EQ(Decimal::from_string("0.0000000000005", RoundingMode::HalfUp).to_string(),
              "0.000000000001");
    EXPECT_EQ(Decimal::from_string("0.0000000000005", RoundingMode::HalfDown).to_string(), "0");
    EXPECT_EQ(Decimal::from_string("-0.0000000000005", RoundingMode::HalfUp).to_string(),
              "-0.000000000001");
    EXPECT_EQ(Decimal::from_string("-0.0000000000005", RoundingMode::HalfDown).to_string(), "0");

    // Round to 2 decimal places
    const Decimal pos_tie_even = Decimal::from_string("10.245");
    const Decimal pos_tie_odd = Decimal::from_string("10.255");
    const Decimal neg_tie_odd = Decimal::from_string("-10.255");
    const Decimal pos_non_tie = Decimal::from_string("10.241");
    const Decimal neg_non_tie = Decimal::from_string("-10.241");

    EXPECT_EQ(pos_tie_even.round(2, RoundingMode::HalfEven).to_string(), "10.24");
    EXPECT_EQ(pos_tie_odd.round(2, RoundingMode::HalfEven).to_string(), "10.26");
    EXPECT_EQ(pos_tie_even.round(2, RoundingMode::HalfUp).to_string(), "10.25");
    EXPECT_EQ(pos_tie_odd.round(2, RoundingMode::HalfDown).to_string(), "10.25");
    EXPECT_EQ(neg_tie_odd.round(2, RoundingMode::HalfUp).to_string(), "-10.26");
    EXPECT_EQ(neg_tie_odd.round(2, RoundingMode::HalfDown).to_string(), "-10.25");

    EXPECT_EQ(pos_non_tie.round(2, RoundingMode::Up).to_string(), "10.25");
    EXPECT_EQ(pos_non_tie.round(2, RoundingMode::Down).to_string(), "10.24");
    EXPECT_EQ(pos_non_tie.round(2, RoundingMode::Ceiling).to_string(), "10.25");
    EXPECT_EQ(pos_non_tie.round(2, RoundingMode::Floor).to_string(), "10.24");

    EXPECT_EQ(neg_non_tie.round(2, RoundingMode::Up).to_string(), "-10.25");
    EXPECT_EQ(neg_non_tie.round(2, RoundingMode::Down).to_string(), "-10.24");
    EXPECT_EQ(neg_non_tie.round(2, RoundingMode::Ceiling).to_string(), "-10.24");
    EXPECT_EQ(neg_non_tie.round(2, RoundingMode::Floor).to_string(), "-10.25");

    EXPECT_THROW((void)pos_tie_even.round(-1), DecimalError);
    EXPECT_THROW((void)pos_tie_even.round(13), DecimalError);
}

TEST(DecimalTest, LargeMultiplicationAndDivisionAvoidIntermediateOverflow) {
    // Both operands fit in int128 (10^21 scaled), product 10^42 > INT128_MAX,
    // but final scaled result 10^18 (10^30 scaled) fits cleanly in int128.
    const Decimal a = Decimal::from_string("1000000000");
    const Decimal b = Decimal::from_string("1000000000");
    EXPECT_EQ((a * b).to_string(), "1000000000000000000");

    // Verify 256-bit division numerator a * 10^12 does not overflow for huge values.
    const Decimal huge = Decimal::from_string("10000000000000000000000000");  // 10^25
    EXPECT_EQ((huge / Decimal::from_int(2)).to_string(), "5000000000000000000000000");
    EXPECT_EQ((huge / huge).to_string(), "1");
}

TEST(DecimalTest, OverflowAndDivisionByZero) {
    const Decimal max_int = Decimal::from_int(std::numeric_limits<int64_t>::max());
    const Decimal big = max_int * Decimal::from_int(1000000);
    EXPECT_GT(big, Decimal::zero());

    const yubi::pricing::int128_t raw_max =
        static_cast<yubi::pricing::int128_t>((static_cast<yubi::pricing::uint128_t>(1) << 127) - 1);
    const yubi::pricing::int128_t raw_min = -raw_max - 1;

    const Decimal dec_max = Decimal::from_scaled(raw_max);
    const Decimal dec_min = Decimal::from_scaled(raw_min);

    EXPECT_THROW((void)(dec_max + Decimal::from_scaled(1)), DecimalOverflowError);
    EXPECT_THROW((void)(dec_min - Decimal::from_scaled(1)), DecimalOverflowError);
    EXPECT_THROW((void)dec_min.negate(), DecimalOverflowError);
    EXPECT_THROW((void)dec_min.abs(), DecimalOverflowError);
    EXPECT_THROW((void)(dec_max * Decimal::from_int(2)), DecimalOverflowError);
    EXPECT_THROW((void)(dec_max / Decimal::from_string("0.5")), DecimalOverflowError);
    EXPECT_THROW((void)Decimal::from_string("1e30"), DecimalOverflowError);

    EXPECT_THROW((void)(Decimal::one() / Decimal::zero()), DecimalDivisionByZeroError);
    EXPECT_THROW((void)Decimal::one().div_int(0), DecimalDivisionByZeroError);
    EXPECT_THROW((void)Decimal::zero().pow_int(-1), DecimalDivisionByZeroError);
}

TEST(DecimalTest, FormattingDecimals) {
    const Decimal val = Decimal::from_string("1234.56789");
    EXPECT_EQ(val.to_string(), "1234.56789");
    EXPECT_EQ(val.to_string(2), "1234.57");
    EXPECT_EQ(val.to_string(0), "1235");
    EXPECT_EQ(val.to_string(14), "1234.56789000000000");
    EXPECT_EQ(Decimal::zero().to_string(4), "0.0000");
}

TEST(DecimalTest, ParityAgainstBoostMultiprecisionCppDecFloat50) {
    // Compare multi-step financial calculation against 50-digit Boost reference.
    const std::string face_str = "1000000.00";
    const std::string coupon_str = "0.06375";
    const std::string yf_str = "0.497267759563";  // e.g., 182 / 366
    const std::string yield_str = "0.0525";

    const Decimal face = Decimal::from_string(face_str);
    const Decimal coupon = Decimal::from_string(coupon_str);
    const Decimal yf = Decimal::from_string(yf_str);
    const Decimal y = Decimal::from_string(yield_str);

    const Decimal coupon_cf = face * coupon * yf;
    const Decimal discount_base = Decimal::one() + y.div_int(2);
    const Decimal df_10 = discount_base.pow_int(-10);
    const Decimal pv = coupon_cf * df_10;

    const cpp_dec_float_50 ref_face(face_str);
    const cpp_dec_float_50 ref_coupon(coupon_str);
    const cpp_dec_float_50 ref_yf(yf_str);
    const cpp_dec_float_50 ref_y(yield_str);

    const cpp_dec_float_50 ref_cf = ref_face * ref_coupon * ref_yf;
    const cpp_dec_float_50 ref_base = cpp_dec_float_50(1) + ref_y / cpp_dec_float_50(2);
    cpp_dec_float_50 ref_df = cpp_dec_float_50(1);
    for (int i = 0; i < 10; ++i) {
        ref_df /= ref_base;
    }
    const cpp_dec_float_50 ref_pv = ref_cf * ref_df;

    const cpp_dec_float_50 dec_df_as_ref(df_10.to_string());
    EXPECT_LT(boost::multiprecision::abs(dec_df_as_ref - ref_df), cpp_dec_float_50("1e-11"))
        << "Decimal DF=" << df_10.to_string() << ", Reference DF=" << ref_df.str(20);

    const cpp_dec_float_50 dec_pv_as_ref(pv.to_string());
    const cpp_dec_float_50 abs_err = boost::multiprecision::abs(dec_pv_as_ref - ref_pv);
    const cpp_dec_float_50 rel_err = abs_err / boost::multiprecision::abs(ref_pv);
    EXPECT_LT(rel_err, cpp_dec_float_50("1e-11"))
        << "Decimal PV=" << pv.to_string() << ", Reference PV=" << ref_pv.str(20);
    EXPECT_LT(abs_err, cpp_dec_float_50("1e-7"))
        << "Decimal PV=" << pv.to_string() << ", Reference PV=" << ref_pv.str(20);
}

}  // namespace

