/* The arithmetic of Calculator: see calc.h. */
#include "calc.h"

#include <cmath>

namespace calc {
static int level_of(View op) { return op == "xʸ" ? 3 : op == "×" || op == "÷" ? 2 : op == "+" || op == "−" ? 1 : 0; }
bool is_operator(View k) { return level_of(k); }

bool is_digit(View one)
{
    static const gunichar more[][2] = { { 0xb2, 0xb3 }, { 0xb9, 0xb9 }, { 0x1369, 0x1371 }, { 0x19da, 0x19da }, { 0x2070, 0x2070 }, { 0x2074, 0x2079 }, { 0x2080, 0x2089 }, { 0x2460, 0x2468 }, { 0x2474, 0x247c }, { 0x2488, 0x2490 }, { 0x24ea, 0x24ea }, { 0x24f5, 0x24fd },
                                       { 0x24ff, 0x24ff }, { 0x2776, 0x277e }, { 0x2780, 0x2788 }, { 0x278a, 0x2792 }, { 0x10a40, 0x10a43 }, { 0x10e60, 0x10e68 }, { 0x11052, 0x1105a }, { 0x1f100, 0x1f10a } };
    auto v = chars(one);
    if (v.empty()) return false;
    for (auto c : v) if (!g_unichar_isdigit(c) && !std::any_of(std::begin(more), std::end(more), [c](auto &r) { return c >= r[0] && c <= r[1]; })) return false;
    return true;
}

static Decimal apply(View op, const Decimal &a, const Decimal &b)
{
    if (op == "+") return a + b;
    if (op == "−") return a - b;
    if (op == "×") return a * b;
    if (op == "÷") return a / b;
    return Decimal::exactly(std::pow(a.real(), b.real()));
}

void Engine::clear() { text = "0"; exact.reset(); stack.clear(); fresh = true; error = false; last.reset(); tape.clear(); }

Decimal Engine::value() const
{
    if (exact) return *exact;                           // more digits than the display shows
    try { return Decimal::parse(text); } catch (const Decimal::Error &) { return 0; }
}

void Engine::show(const Decimal &given)
{
    if (!given.finite()) throw Decimal::Error("not a number");
    exact = given;
    if (given.zero()) text = "0";
    else {
        Decimal d = given.normalize();
        int64_t e = d.adjusted();
        if (e > 14 || e < -9) {
            Parts p = partition(swap_all(swap_all(d.scientific(10), "E+", "e"), "E-", "e-"), "e");
            text = (has(p.a, ".") ? rstrip(rstrip(p.a, "0"), ".") : p.a) + "e" + p.b;
        } else { text = d.round((int)std::max<int64_t>(0, 14 - std::max<int64_t>(e, 0))).plain(); if (has(text, ".")) text = rstrip(rstrip(text, "0"), "."); }
    }
    fresh = true;
}

void Engine::digit(const Str &c)
{
    if (error) clear();
    exact.reset();
    if (fresh) { text = c != "." ? c : "0."; fresh = false; return; }
    if ((c == "." && has(text, ".")) || length(text) > 17) return;
    text = text == "0" && c != "." ? c : text + c;
}

void Engine::back()
{
    if (fresh) return;
    Str less = cut(text, 0, -1);
    text = length(text) > 1 && less != "-" ? less : "0";
}

void Engine::reduce(int level)
{
    while (stack.size() >= 2 && stack.back().op != "(" && level_of(stack.back().op) >= level) {
        Str op = stack.back().op; stack.pop_back();
        Decimal a = stack.back().v; stack.pop_back();
        show(apply(op, a, value()));
    }
}

void Engine::guard(const std::function<void()> &fn)
{
    try { fn(); } catch (const Decimal::Error &) { text = "Error"; stack.clear(); error = fresh = true; }
}

void Engine::operator_(const Str &op)
{
    if (error) return;
    if (fresh && !stack.empty() && stack.back().op != "(" && !last) { stack.back() = { op, {} }; return; }
    guard([&] {
        tape.push_back(text + " " + op);
        reduce(level_of(op)); stack.push_back({ "", value() }); stack.push_back({ op, {} }); fresh = true; last.reset();
    });
}

void Engine::equals()
{
    if (error) return;
    guard([&] {
        if (last && stack.empty()) { auto [op, b] = *last; tape.push_back(text + " " + op + " " + b.text()); show(apply(op, value(), b)); }
        else if (!stack.empty()) {
            tape.push_back(text);
            std::optional<std::pair<Str, Decimal>> keep;
            if (stack.back().op != "(") keep = { stack.back().op, value() };
            while (!stack.empty()) {
                if (stack.back().op == "(") { stack.pop_back(); continue; }
                reduce(0);
            }
            last = keep;
        } else return;
        tape.push_back("= " + text); tape.push_back("");
    });
}

void Engine::paren(bool open)
{
    if (open) { stack.push_back({ "(", {} }); fresh = true; }
    else if (std::any_of(stack.begin(), stack.end(), [](auto &c) { return c.op == "("; })) guard([&] { reduce(0); stack.pop_back(); });
}

void Engine::unary(const Str &name)
{
    if (error) return;
    constexpr double TO_RAD = M_PI / 180, TO_DEG = 180 / M_PI;
    if (name == "±" && !fresh) { text = text[0] == '-' ? text.substr(1) : text != "0" ? "-" + text : "0"; return; }
    guard([&] {
        Decimal v = value();
        auto clean = [](double x) { return std::fabs(x) < 1e-15 ? 0. : x; };
        auto angle = [&] { return rad ? v.real() : v.real() * TO_RAD; };
        auto trig = [&](double x) { Decimal d = Decimal::exactly(x); if (!d.finite()) throw Decimal::Error("outside of what it is defined for"); show(d.round(16)); };
        auto back = [&](double x) { trig(rad ? x : x * TO_DEG); };
        if (name == "±") show(-v);
        else if (name == "%") show(stack.empty() || (stack.back().op != "+" && stack.back().op != "−") ? v / 100 : stack[stack.size() - 2].v * v / 100);
        else if (name == "√") show(v.sqrt());
        else if (name == "x²") show(v * v);
        else if (name == "1/x") show(1 / v);
        else if (name == "sin") trig(clean(std::sin(angle())));
        else if (name == "cos") trig(clean(std::cos(angle())));
        else if (name == "tan") trig(std::tan(angle()));
        else if (name == "asin") back(std::asin(v.real()));
        else if (name == "acos") back(std::acos(v.real()));
        else if (name == "atan") back(std::atan(v.real()));
        else if (name == "ln") show(v.ln());
        else if (name == "log") show(v.log10());
        else if (name == "eˣ") show(v.power_of_e());
        else if (name == "x!") {
            if (!v.whole() || compare(v, 0) < 0 || compare(v, 170) > 0) throw Decimal::Error("no factorial");
            show(Decimal::factorial((int)v.real()));
        }
    });
}

void Engine::mem(const Str &k)
{
    if (error) return;
    if (k == "MC") memory = 0;
    else if (k == "MR") show(memory);
    else { memory = memory + (k == "M+" ? value() : -value()); fresh = true; }
}
}
