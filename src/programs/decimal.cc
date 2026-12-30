/* Decimal numbers: see decimal.h.  Whole numbers of any length do the work; ln and exp are series in
 * them, worked out again with more digits until there is no doubt about how to round. */
#include "decimal.h"

#include <cmath>

constexpr int KEEP = 24;                                // digits of a result
constexpr int64_t MOST = 999999, LEAST = -999999, TINY = LEAST - (KEEP - 1);

/* ---- whole numbers from zero up, in pieces of nine digits, the lowest first ---- */
using Big = Vec<uint32_t>;
constexpr uint32_t PIECE = 1000000000;

static void trim(Big &a) { while (!a.empty() && !a.back()) a.pop_back(); }
static Big big(uint64_t v) { Big r; for (; v; v /= PIECE) r.push_back(v % PIECE); return r; }

static Big big(View s)
{
    Big r;
    for (size_t end = s.size(); end;) {
        size_t from = end > 9 ? end - 9 : 0;
        uint32_t v = 0;
        for (size_t i = from; i < end; i++) v = v * 10 + (s[i] - '0');
        r.push_back(v); end = from;
    }
    trim(r);
    return r;
}

static Str text_of(const Big &a)
{
    if (a.empty()) return "0";
    Str s = std::to_string(a.back());
    for (size_t i = a.size() - 1; i--;) { Str p = std::to_string(a[i]); s.append(9 - p.size(), '0'); s += p; }
    return s;
}

static int compare(const Big &a, const Big &b)
{
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    for (size_t i = a.size(); i--;) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

static Big add(Big a, const Big &b)
{
    if (a.size() < b.size()) a.resize(b.size());
    uint32_t c = 0;
    for (size_t i = 0; i < a.size(); i++) { uint32_t v = a[i] + (i < b.size() ? b[i] : 0) + c; c = v >= PIECE; a[i] = c ? v - PIECE : v; }
    if (c) a.push_back(1);
    return a;
}

static Big less(Big a, const Big &b)                    // a - b, where a is not the smaller
{
    int c = 0;
    for (size_t i = 0; i < a.size(); i++) { int64_t v = (int64_t)a[i] - (i < b.size() ? b[i] : 0) - c; c = v < 0; a[i] = (uint32_t)(c ? v + PIECE : v); }
    trim(a);
    return a;
}

static Big times(const Big &a, const Big &b)
{
    if (a.empty() || b.empty()) return {};
    Big r(a.size() + b.size());
    for (size_t i = 0; i < a.size(); i++) {
        uint64_t c = 0;
        for (size_t j = 0; j < b.size() || c; j++) { uint64_t v = r[i + j] + c + (j < b.size() ? (uint64_t)a[i] * b[j] : 0); r[i + j] = v % PIECE; c = v / PIECE; }
    }
    trim(r);
    return r;
}

static Big over(Big a, uint32_t d, uint32_t *rest = nullptr)
{
    uint64_t c = 0;
    for (size_t i = a.size(); i--;) { c = c * PIECE + a[i]; a[i] = (uint32_t)(c / d); c %= d; }
    if (rest) *rest = (uint32_t)c;
    trim(a);
    return a;
}

/* Long division: each piece of the quotient is guessed from the first ones, and the guess is never far off. */
static Big over(const Big &a, const Big &b, bool *rest = nullptr)
{
    if (b.size() == 1) { uint32_t r; Big q = over(a, b[0], &r); if (rest) *rest = r; return q; }
    if (compare(a, b) < 0) { if (rest) *rest = !a.empty(); return {}; }
    uint32_t k = PIECE / (b.back() + 1);
    Big u = times(a, big(k)), v = times(b, big(k));
    u.resize(std::max(u.size(), a.size()) + 1);
    size_t n = v.size(), m = u.size() - n;
    Big q(m);
    for (size_t j = m; j--;) {
        uint64_t top = (uint64_t)u[j + n] * PIECE + u[j + n - 1], g = top / v[n - 1], r = top % v[n - 1];
        while (g >= PIECE || g * v[n - 2] > r * PIECE + u[j + n - 2]) { g--; r += v[n - 1]; if (r >= PIECE) break; }
        int64_t c = 0;
        for (size_t i = 0; i <= n; i++) {
            int64_t x = (int64_t)u[j + i] - c - (int64_t)(i < n ? g * v[i] % PIECE : 0);
            c = i < n ? (int64_t)(g * v[i] / PIECE) : 0;
            if (x < 0) { x += PIECE; c++; }
            if (x < 0) { x += PIECE; c++; }
            u[j + i] = (uint32_t)x;
        }
        if (c) {
            g--;
            uint32_t up = 0;
            for (size_t i = 0; i <= n; i++) { uint32_t x = u[j + i] + (i < n ? v[i] : 0) + up; up = x >= PIECE; u[j + i] = up ? x - PIECE : x; }
        }
        q[j] = (uint32_t)g;
    }
    if (rest) { *rest = false; for (auto x : u) if (x) *rest = true; }
    trim(q);
    return q;
}

static Big ten_to(int64_t n) { Big r(n / 9); uint32_t v = 1; for (int i = n % 9; i--;) v *= 10; r.push_back(v); return r; }

/* ---- rounding ---- */
static Str bare(View s) { size_t i = s.find_first_not_of('0'); return i == View::npos ? "0" : Str(s.substr(i)); }

/* Leaves the first n digits, or none for n = 0; more: something not zero came after them. */
static Str shorter(const Str &d, int64_t n, bool more)
{
    Str r = n > 0 ? d.substr(0, n) : "0";
    if (n < 0) return r;
    char c = d[n];
    bool rest = more || d.find_first_not_of('0', n + 1) != Str::npos;
    if (c < '5' || (c == '5' && !rest && (r.back() - '0') % 2 == 0)) return r;
    size_t i = r.size();
    while (i && r[i - 1] == '9') r[--i] = '0';
    if (i) r[i - 1]++; else r.insert(0, "1");
    return r;
}

/* The end of every sum: at most KEEP digits, and a power of ten that is within bounds. */
static Decimal finish(Decimal d, bool more = false)
{
    if (d.zero()) { d.exp = std::clamp(d.exp, TINY, MOST); return d; }
    int64_t to = std::max(d.adjusted() - (KEEP - 1), TINY);
    if (d.exp < to) {
        d.digits = shorter(d.digits, (int64_t)d.digits.size() - (to - d.exp), more); d.exp = to;
        if ((int)d.digits.size() > KEEP) { d.digits.pop_back(); d.exp++; }      // 9.99 became 10.0
        d.digits = bare(d.digits);
    }
    if (!d.zero() && d.adjusted() > MOST) throw Decimal::Error("too large");
    return d;
}

static Decimal made(bool neg, Str digits, int64_t exp) { Decimal d; d.neg = neg; d.digits = std::move(digits); d.exp = exp; return d; }

/* ---- to and from text and binary ---- */
static int digit_of(gunichar c) { return c < 0x80 ? (c >= '0' && c <= '9' ? (int)c - '0' : -1) : g_unichar_digit_value(c); }

Decimal Decimal::parse(View text)
{
    static const Re number(R"(([-+]?)(?:(\d*)(?:\.(\d*))?(?:[eE]([-+]?\d+))?|(inf|infinity)|s?nan(\d*))\z)", "i");
    Str s;
    for (auto c : chars(strip(text))) { int v = digit_of(c); if (v >= 0) s += (char)('0' + v); else if (c != '_') s += utf8(c); }
    Match m = number.match(s);
    if (!m) throw Error("not a number");
    Decimal d;
    d.neg = m[1] == "-";
    if (m.took(5)) { d.kind = INFINITE; return d; }
    if (m.took(6)) { d.kind = NAN_; return d; }
    Str a = m[2], b = m[3], e = m[4];
    if (a.empty() && b.empty()) throw Error("not a number");
    d.digits = bare(a + b);
    if (!e.empty()) {
        bool down = e[0] == '-';
        Str n = bare(lstrip(e, "+-"));
        d.exp = n.size() > 18 ? n.size() > 19 ? 9000000000000000000 : std::min(std::stoull(n), 9000000000000000000ull) : std::stoll(n);
        if (down) d.exp = -d.exp;
    }
    d.exp -= (int64_t)b.size();
    constexpr int64_t FAR = 999999999999999999;         // where an exact number ends
    if (d.zero() ? d.exp > FAR || d.exp < -2 * FAR + 1 : d.adjusted() > FAR || d.exp < -2 * FAR + 1) throw Error("out of bounds");
    return d;
}

Decimal Decimal::exactly(double v)
{
    Decimal d;
    d.neg = std::signbit(v);
    if (std::isnan(v)) { d.kind = NAN_; return d; }
    if (std::isinf(v)) { d.kind = INFINITE; return d; }
    if (v == 0) return d;
    int e;
    uint64_t m = (uint64_t)std::ldexp(std::frexp(std::fabs(v), &e), 53);
    for (e -= 53; e < 0 && m % 2 == 0; e++) m /= 2;
    Big b = big(m), two = big(1u << 20), five = big(9765625);           // 2^20, 5^10
    for (int n = e; n > 0; n -= 20) b = times(b, n >= 20 ? two : big(1u << n));
    for (int n = -e; n > 0; n -= 10) { uint32_t f = 1; if (n < 10) for (int i = 0; i < n; i++) f *= 5; b = times(b, n >= 10 ? five : big(f)); }
    d.digits = text_of(b); d.exp = std::min(e, 0);
    return d;
}

Decimal Decimal::factorial(int n) { Big b = big(1); for (int i = 2; i <= n; i++) b = times(b, big(i)); return made(false, text_of(b), 0); }

double Decimal::real() const
{
    if (kind == NAN_) return NAN;
    double v = kind == INFINITE ? HUGE_VAL : g_ascii_strtod((digits + "e" + std::to_string(exp)).c_str(), nullptr);
    return neg ? -v : v;
}

bool Decimal::whole() const
{
    if (!finite()) return false;
    if (exp >= 0 || zero()) return true;
    size_t last = digits.find_last_not_of('0');
    return (int64_t)(digits.size() - 1 - last) >= -exp;
}

static Str plain_digits(const Str &d, int64_t exp)
{
    if (exp >= 0) return d == "0" ? d : d + Str(exp, '0');
    int64_t point = (int64_t)d.size() + exp;
    return point > 0 ? d.substr(0, point) + "." + d.substr(point) : "0." + Str(-point, '0') + d;
}

static const char *sign(const Decimal &d) { return d.neg ? "-" : ""; }
static const char *odd(const Decimal &d) { return d.kind == Decimal::NAN_ ? "NaN" : "Infinity"; }
Str Decimal::plain() const { return Str(sign(*this)) + (finite() ? plain_digits(digits, exp) : odd(*this)); }

Str Decimal::text() const
{
    if (!finite()) return Str(sign(*this)) + odd(*this);
    int64_t e = adjusted();
    if (exp <= 0 && e >= -6) return plain();
    return sign(*this) + digits.substr(0, 1) + (digits.size() > 1 ? "." + digits.substr(1) : "") + (e < 0 ? "E-" : "E+") + std::to_string(std::abs(e));
}

Str Decimal::scientific(int places) const
{
    if (!finite()) return Str(sign(*this)) + odd(*this);
    Str d = digits;
    int64_t e = zero() ? exp + places : adjusted();
    if ((int)d.size() > places + 1) { d = shorter(d, places + 1, false); if ((int)d.size() > places + 1) { d.pop_back(); e++; } }
    d.append(places + 1 - d.size(), '0');
    return sign(*this) + d.substr(0, 1) + (places ? "." + d.substr(1) : "") + (e < 0 ? "E-" : "E+") + std::to_string(std::abs(e));
}

/* ---- sums ---- */
int compare(const Decimal &a, const Decimal &b)
{
    int x = a.zero() ? 0 : a.neg ? -1 : 1, y = b.zero() ? 0 : b.neg ? -1 : 1;
    if (x != y || !x) return x < y ? -1 : x > y;
    if (a.adjusted() != b.adjusted()) return (a.adjusted() < b.adjusted() ? -1 : 1) * x;
    Str p = a.digits, q = b.digits;
    p.resize(std::max(p.size(), q.size()), '0'); q.resize(p.size(), '0');
    int c = p.compare(q);
    return c < 0 ? -x : c > 0 ? x : 0;
}

Decimal operator+(const Decimal &x, const Decimal &y)
{
    Decimal a = x, b = y;
    if (a.exp < b.exp) std::swap(a, b);                 // a is the one that gets zeros
    int64_t n = a.exp - b.exp;
    if (a.zero()) { a.exp = b.exp; n = 0; }
    int64_t cut = std::min(a.exp, a.adjusted() - KEEP) - 2;
    if (n && b.zero() && b.exp < cut) { b.exp = cut; n = a.exp - cut; }
    else if (n && b.adjusted() < cut) { b = made(b.neg, "1", cut); n = a.exp - cut; }       // too small to matter but for the direction
    Big p = times(big(a.digits), ten_to(n)), q = big(b.digits);
    if (a.neg == b.neg) return finish(made(a.neg, text_of(add(p, q)), b.exp));
    int c = compare(p, q);
    if (!c) return finish(made(false, "0", b.exp));
    return finish(c > 0 ? made(a.neg, text_of(less(p, q)), b.exp) : made(b.neg, text_of(less(q, p)), b.exp));
}

static Decimal other(Decimal d) { d.neg = !d.neg; return d; }
Decimal operator-(const Decimal &a, const Decimal &b) { return a + other(b); }
Decimal Decimal::operator-() const { return finish(made(!neg && !zero(), digits, exp)); }
Decimal operator*(const Decimal &a, const Decimal &b) { return finish(made(a.neg != b.neg, text_of(times(big(a.digits), big(b.digits))), a.exp + b.exp)); }

/* Takes zeros off the end until the power of ten is the one it should have. */
static Decimal towards(Decimal d, int64_t exp) { while (d.exp < exp && d.digits.size() > 1 && d.digits.back() == '0') { d.digits.pop_back(); d.exp++; } return d; }

Decimal operator/(const Decimal &a, const Decimal &b)
{
    if (b.zero()) throw Decimal::Error("divided by zero");
    if (a.zero()) return finish(made(a.neg != b.neg, "0", a.exp - b.exp));
    int64_t n = std::max<int64_t>(0, (int64_t)b.digits.size() - (int64_t)a.digits.size() + KEEP + 1);
    bool rest;
    Str q = text_of(over(times(big(a.digits), ten_to(n)), big(b.digits), &rest));
    Decimal d = made(a.neg != b.neg, q, a.exp - b.exp - n);
    if (rest) return finish(d, true);
    return finish(towards(d, a.exp - b.exp));
}

Decimal Decimal::normalize() const
{
    Decimal d = finish(*this);
    if (d.zero()) { d.exp = 0; return d; }
    return towards(d, MOST);
}

Decimal Decimal::round(int places) const
{
    Decimal d = *this;
    if (d.zero()) { d.exp = -places; return d; }
    if (d.exp < -places) { d.digits = bare(shorter(d.digits, (int64_t)d.digits.size() - (-places - d.exp), false)); d.exp = -places; }
    else {
        if (d.adjusted() + places >= KEEP) throw Error("too many digits");
        d.digits.append(d.exp + places, '0'); d.exp = -places;
    }
    if ((int)d.digits.size() > KEEP) throw Error("too many digits");
    return d;
}

static Big root(const Big &a, bool *rest)
{
    Big x = ten_to((int64_t)text_of(a).size() / 2 + 1);                 // Newton's way, from above
    for (;;) { Big y = over(add(x, over(a, x)), 2); if (compare(y, x) >= 0) break; x = y; }
    *rest = compare(times(x, x), a) != 0;
    return x;
}

Decimal Decimal::sqrt() const
{
    int64_t ideal = exp >= 0 ? exp / 2 : -((1 - exp) / 2);
    if (zero()) return finish(made(neg, "0", ideal));
    if (neg) throw Error("the root of a negative number");
    int64_t n = std::max<int64_t>(0, 2 * (KEEP + 1) - (int64_t)digits.size());
    if ((exp - n) % 2) n++;
    bool rest;
    Big r = root(times(big(digits), ten_to(n)), &rest);
    Decimal d = made(false, text_of(r), (exp - n) / 2);
    return rest ? finish(d, true) : finish(towards(d, ideal));
}

/* ---- series; numbers here are whole numbers of units of 10^-p ---- */
struct Signed { bool neg = false; Big v; };
static Signed plus(const Signed &a, const Signed &b)
{
    if (a.neg == b.neg) return { a.neg, add(a.v, b.v) };
    return compare(a.v, b.v) >= 0 ? Signed{ a.neg, less(a.v, b.v) } : Signed{ b.neg, less(b.v, a.v) };
}

static Big ln_ten(int64_t p)                            // 46 atanh 1/31 + 34 atanh 1/49 + 20 atanh 1/161
{
    static int64_t have = 0;
    static Big kept;
    if (have != p) {
        Big sum, one = ten_to(p);
        for (auto [k, d] : { std::pair{ 46u, 31u }, { 34u, 49u }, { 20u, 161u } }) {
            Big t = over(times(one, big(k)), d);
            for (uint32_t n = 1; !t.empty(); n += 2) { sum = add(sum, over(t, n)); t = over(t, d * d); }
        }
        kept = sum; have = p;
    }
    return kept;
}

constexpr int SPARE = 12;                               // digits that may be wrong
static Big units(const Decimal &d, int64_t p) { int64_t n = d.exp + p; return n >= 0 ? times(big(d.digits), ten_to(n)) : -n > (int64_t)d.digits.size() ? Big{} : over(big(d.digits), ten_to(-n)); }
static Big drop(const Big &a, int64_t n) { return over(a, ten_to(n)); }

/* ln d, of a positive one: d is y × 10^k with y near 1, and ln y is 2 atanh((y-1)/(y+1)). */
static Signed ln_units(const Decimal &d, int64_t p)
{
    int64_t k = d.adjusted();
    Decimal y = made(false, d.digits, d.exp - k);
    if (y.digits[0] > '3') { y.exp--; k++; }
    Big one = ten_to(p), v = units(y, p);
    bool neg = compare(v, one) < 0;
    Big z = over(times(neg ? less(one, v) : less(v, one), one), add(v, one)), z2 = drop(times(z, z), p), t = z, sum;
    for (uint32_t n = 1; !t.empty(); n += 2) { sum = add(sum, over(t, n)); t = drop(times(t, z2), p); }
    return plus({ neg, times(sum, big(2)) }, { k < 0, drop(times(ln_ten(p + SPARE), big((uint64_t)std::abs(k))), SPARE) });
}

/* Rounds a value of which the last SPARE digits are not sure; false if that leaves a doubt. */
static bool sure(const Signed &v, int64_t p, int64_t shift, Decimal *out)
{
    Big e = ten_to(SPARE);
    if (compare(v.v, times(e, e)) < 0) return false;
    Decimal a = made(v.neg, text_of(less(v.v, e)), shift - p), b = made(v.neg, text_of(add(v.v, e)), shift - p);
    a = finish(a, true); b = finish(b, true);
    if (a.digits != b.digits || a.exp != b.exp) return false;
    *out = a;
    return true;
}

static bool power_of_ten(const Decimal &d) { return d.digits[0] == '1' && d.digits.find_first_not_of('0', 1) == Str::npos; }

static Decimal nothing_there() { Decimal d; d.kind = Decimal::INFINITE; d.neg = true; return d; }

Decimal Decimal::ln() const
{
    if (zero()) return nothing_there();
    if (neg) throw Error("the logarithm of a negative number");
    if (power_of_ten(*this) && !adjusted()) return 0;
    Decimal r;
    for (int64_t p = 2 * KEEP + 2 * SPARE;; p *= 2) if (sure(ln_units(*this, p), p, 0, &r)) return r;
}

Decimal Decimal::log10() const
{
    if (zero()) return nothing_there();
    if (neg) throw Error("the logarithm of a negative number");
    if (power_of_ten(*this)) { int64_t e = adjusted(); return finish(made(e < 0, std::to_string(std::abs(e)), 0)); }
    Decimal r;
    for (int64_t p = 2 * KEEP + 2 * SPARE;; p *= 2) {
        Signed v = ln_units(*this, p);
        if (sure({ v.neg, over(times(v.v, ten_to(p)), ln_ten(p)) }, p, 0, &r)) return r;
    }
}

Decimal Decimal::power_of_e() const
{
    if (zero()) return 1;
    if (adjusted() > 7) { if (neg) return made(false, "0", TINY); throw Error("too large"); }
    if (adjusted() < -KEEP - 2) return made(false, "1" + Str(KEEP - 1, '0'), 1 - KEEP);     // nothing but one
    Decimal r;
    for (int64_t p = 2 * KEEP + 2 * SPARE;; p *= 2) {
        Big one = ten_to(p), ten = ln_ten(p + SPARE), x = units(*this, p + SPARE), k = over(x, ten), rest = less(x, times(k, ten));
        int64_t n = k.empty() ? 0 : k[0];
        if (neg && !rest.empty()) { rest = less(ten, rest); n++; }
        rest = drop(rest, SPARE);
        Big t = one, sum;
        for (uint32_t i = 1; !t.empty(); i++) { sum = add(sum, t); t = over(drop(times(t, rest), p), i); }
        if (sure({ false, sum }, p, neg ? -n : n, &r)) return r;
    }
}
