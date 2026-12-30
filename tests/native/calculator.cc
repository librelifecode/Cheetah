/* Sums, as in tests/test_core.py, and the decimal numbers under them against what Python says. */
#include "check.h"
#include "../../src/programs/calc.h"

static Str sum(const Str &keys)
{
    calc::Engine e;
    for (auto &k : words_of(keys)) {
        if (calc::is_operator(k)) e.operator_(k);
        else if (k == "=") e.equals();
        else if (k == "(" || k == ")") e.paren(k == "(");
        else if (g_ascii_isdigit(k[0]) || k[0] == '.') for (char c : k) e.digit(Str(1, c));
        else e.unary(k);
    }
    return e.text;
}

TEST(sums)
{
    const Str rows[][2] = { { "2 + 3 × 4 =", "14" }, { "( 2 + 3 ) × 4 =", "20" }, { "0.1 + 0.2 =", "0.3" }, { "5 + = =", "15" }, { "7 ÷ 0 =", "Error" }, { "200 + 10 % =", "220" }, { "9 √", "3" }, { "2 xʸ 10 =", "1024" }, { "5 x!", "120" }, { "3 − + 4 =", "7" },
                            { "1 ÷ 3 × 3 =", "1" }, { "2 √ x² + 1 =", "3" }, { "1 ÷ 3 = ± =", "-0.11111111111111" } };
    for (auto &r : rows) SAME(sum(r[0]), r[1]);
}

TEST(decimals)
{
    auto d = [](const char *s) { return Decimal::parse(s); };
    SAME((d("1") / d("3")).text(), "0.333333333333333333333333"); SAME((d("1.50") * d("2")).text(), "3.00"); SAME((d("6") / d("4")).text(), "1.5"); SAME((d("1E+30") + d("1")).text(), "1.00000000000000000000000E+30");
    SAME(d("2").sqrt().text(), "1.41421356237309504880169"); SAME(d("2").ln().text(), "0.693147180559945309417232"); SAME(d("2").log10().text(), "0.301029995663981195213739"); SAME(d("1000").log10().text(), "3");
    SAME(d("1").power_of_e().text(), "2.71828182845904523536029"); SAME(d("0").power_of_e().text(), "1"); SAME(d("1e-30").power_of_e().text(), "1.00000000000000000000000");
    SAME(Decimal::exactly(.1).text(), "0.1000000000000000055511151231257827021181583404541015625"); SAME(d("2.5").round(0).text(), "2"); SAME(d("0.0000001").text(), "1E-7"); SAME(d("12345.678").scientific(3), "1.235E+4"); SAME(d("1200").normalize().text(), "1.2E+3");
    SAME(d(" 1_000.5 ").text(), "1000.5"); SAME(d("٣").text(), "3");
    THROWS(d("")); THROWS(d("²")); THROWS(d("1") / d("0")); THROWS(d("-1").sqrt()); THROWS(d("9e999999") * d("10")); THROWS(d("1e10").round(16));
}

TEST(tape)
{
    calc::Engine e;
    for (auto *k : { "5", "+", "2", "=", "=" }) if (Str(k) == "+") e.operator_(k); else if (Str(k) == "=") e.equals(); else e.digit(k);
    SAME(e.tape, Strs{ "5 +", "2", "= 7", "", "7 + 2", "= 9", "" });
}
TESTS
