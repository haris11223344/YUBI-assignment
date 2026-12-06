#include <gtest/gtest.h>

#include <boost/multiprecision/cpp_dec_float.hpp>

#include "pricing/decimal_math.hpp"

namespace {

using boost::multiprecision::cpp_dec_float_50;
using yubi::pricing::Decimal;
using yubi::pricing::decimal_exp;
using yubi::pricing::decimal_ln;
using yubi::pricing::decimal_pow;
using yubi::pricing::DecimalError;
using yubi::pricing::DecimalOverflowError;

TEST(DecimalMathTest, ExpAndLnParityAgainstBoost) {
    EXPECT_EQ(decimal_exp(Decimal::zero()), Decimal::one());
    EXPECT_EQ(decimal_ln(Decimal::one()), Decimal::zero());

    const char* exp_inputs[] = {"-10.5", "-2.25", "-0.05", "0.05", "1.0", "5.5", "12.345"};
    for (const char* s : exp_inputs) {
        const Decimal x = Decimal::from_string(s);
        const Decimal actual = decimal_exp(x);
        const cpp_dec_float_50 ref = boost::multiprecision::exp(cpp_dec_float_50(s));
        const cpp_dec_float_50 abs_err =
            boost::multiprecision::abs(cpp_dec_float_50(actual.to_string()) - ref);
        const cpp_dec_float_50 denom =
            boost::multiprecision::max(cpp_dec_float_50(1), boost::multiprecision::abs(ref));
        EXPECT_LT(abs_err / denom, cpp_dec_float_50("1e-11")) << "x=" << s;
    }

    const char* ln_inputs[] = {"0.001", "0.25", "0.95", "1.02625", "2.718281828459", "1000.5", "1e12"};
    for (const char* s : ln_inputs) {
        const Decimal x = Decimal::from_string(s);
        const Decimal actual = decimal_ln(x);
        const cpp_dec_float_50 ref = boost::multiprecision::log(cpp_dec_float_50(s));
        const cpp_dec_float_50 abs_err =
            boost::multiprecision::abs(cpp_dec_float_50(actual.to_string()) - ref);
        EXPECT_LT(abs_err, cpp_dec_float_50("1e-11")) << "x=" << s;
    }
}

TEST(DecimalMathTest, FractionalPowAndInvalidDomain) {
    const Decimal base = Decimal::from_string("1.02625");
    const Decimal exp_val = Decimal::from_string("-7.495890410959");
    const Decimal actual = decimal_pow(base, exp_val);
    const cpp_dec_float_50 ref =
        boost::multiprecision::pow(cpp_dec_float_50("1.02625"),
                                   cpp_dec_float_50("-7.495890410959"));
    const cpp_dec_float_50 abs_err =
        boost::multiprecision::abs(cpp_dec_float_50(actual.to_string()) - ref);
    EXPECT_LT(abs_err, cpp_dec_float_50("1e-11"));

    EXPECT_THROW((void)decimal_ln(Decimal::zero()), DecimalError);
    EXPECT_THROW((void)decimal_ln(Decimal::from_int(-1)), DecimalError);
    EXPECT_THROW((void)decimal_exp(Decimal::from_int(70)), DecimalOverflowError);
    EXPECT_THROW((void)decimal_pow(Decimal::from_int(-2), Decimal::from_string("0.5")),
                 DecimalError);
}

}  // namespace
