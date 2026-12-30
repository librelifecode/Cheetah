/* What is behind the keys of Calculator, without a window. */
#pragma once
#include "decimal.h"

namespace calc {
bool is_digit(View one);                                // isdigit(): ² and ① are digits too
bool is_operator(View k);

/* A pocket calculator that respects × before +. */
struct Engine {
    struct Cell { Str op; Decimal v; };                 // an operator or a bracket, or a number if op is empty
    Decimal memory;
    bool rad = true;
    Str text;
    std::optional<Decimal> exact;
    Vec<Cell> stack;
    bool fresh, error;
    std::optional<std::pair<Str, Decimal>> last;
    Strs tape;

    Engine() { clear(); }
    void clear();
    Decimal value() const;
    void show(const Decimal &d);
    void digit(const Str &c);
    void back();
    void operator_(const Str &op);
    void equals();
    void paren(bool open);
    void unary(const Str &name);
    void constant(double v) { show(Decimal::parse(real_text(v))); }
    void mem(const Str &k);
private:
    void reduce(int level);
    void guard(const std::function<void()> &fn);
};
}
