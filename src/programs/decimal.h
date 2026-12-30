/* Decimal numbers that count as people do: twenty-four digits, halves to the even neighbour, and the same
 * answers as Python's decimal with that context.  Text and binary numbers are taken over exactly. */
#pragma once
#include "base.h"

struct Decimal {
    /* What cannot be worked out.  A result that is too large is one too. */
    struct Error : std::runtime_error { using std::runtime_error::runtime_error; };
    enum Kind { FINITE, INFINITE, NAN_ } kind = FINITE;
    bool neg = false;
    Str digits = "0";                                   // without zeros in front
    int64_t exp = 0;                                    // digits × 10^exp

    Decimal() = default;
    Decimal(int v) : neg(v < 0), digits(std::to_string(std::abs((long)v))) {}
    static Decimal parse(View text);                    // throws Error if it is not a number
    static Decimal exactly(double v);
    static Decimal factorial(int n);

    bool finite() const { return kind == FINITE; }
    bool zero() const { return kind == FINITE && digits == "0"; }
    bool whole() const;
    int64_t adjusted() const { return exp + (int64_t)digits.size() - 1; }       // the power of ten of the first digit
    double real() const;
    Str text() const;                                   // str()
    Str plain() const;                                  // "{:f}".format()
    Str scientific(int places) const;                   // "{:.nE}".format()

    Decimal normalize() const;
    Decimal round(int places) const;                    // throws Error if that has more digits than we keep
    Decimal operator-() const;
    Decimal sqrt() const;
    Decimal ln() const;
    Decimal log10() const;
    Decimal power_of_e() const;                         // exp()
};
Decimal operator+(const Decimal &a, const Decimal &b);
Decimal operator-(const Decimal &a, const Decimal &b);
Decimal operator*(const Decimal &a, const Decimal &b);
Decimal operator/(const Decimal &a, const Decimal &b);
int compare(const Decimal &a, const Decimal &b);        // of finite ones
