/* A few words for tests of the C++ programs.  Each file is a program: TEST(name) { SAME(got, want); CHECK(true); } and TESTS at the end.
 * It has a home of its own that is gone afterwards; TMP is a folder in it. */
#pragma once
#include "../../src/programs/ui.h"
#include <cstdio>
#include <iostream>

struct Test { const char *name; void (*run)(); };
inline Vec<Test> tests;
inline int failures = 0;
inline Str TMP;
struct Skip { Str why; };

inline Str shown(const Str &v) { return "“" + v + "”"; }
inline Str shown(const char *v) { return shown(Str(v)); }
inline Str shown(bool v) { return v ? "true" : "false"; }
inline Str shown(double v) { return real_text(v); }
template <class T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool>, int> = 0> Str shown(T v) { return std::to_string(v); }
template <class T> Str shown(const Vec<T> &v);
template <class A, class B> Str shown(const std::pair<A, B> &v) { return "(" + shown(v.first) + ", " + shown(v.second) + ")"; }
template <class T> Str shown(const Vec<T> &v) { Str s = "["; for (size_t i = 0; i < v.size(); i++) s += (i ? ", " : "") + shown(v[i]); return s + "]"; }

template <class A, class B> void same_(const A &a, const B &b, const char *what, const char *file, int line)
{
    if (a == b) return;
    failures++; std::cout << file << ":" << line << ": " << what << "\n    got  " << shown(a) << "\n    want " << shown(b) << std::endl;
}
#define SAME(a, ...) same_(a, __VA_ARGS__, #a, __FILE__, __LINE__)
#define CHECK(a) do { if (!(a)) { failures++; std::cout << __FILE__ << ":" << __LINE__ << ": not so: " << #a << std::endl; } } while (0)
#define THROWS(a) do { bool threw = false; try { a; } catch (const std::exception &) { threw = true; } if (!threw) { failures++; std::cout << __FILE__ << ":" << __LINE__ << ": no error: " << #a << std::endl; } } while (0)
#define SKIP(why) throw Skip{ why }
#define TEST(n) static void test_##n(); static int add_##n = (tests.push_back({ #n, test_##n }), 0); static void test_##n()

/* Runs the main loop until it is so, or the time is up. */
inline bool spin(const std::function<bool()> &so, double limit = 10)
{
    for (double end = monotonic() + limit; !so() && monotonic() < end;) if (!g_main_context_iteration(nullptr, false)) g_usleep(2000);
    return so();
}

inline int run_tests(int argc, char **argv)
{
    start_gtk(&argc, &argv);
    TMP = temp_dir("cheetah-test-");
    for (auto &t : tests) {
        if (argc > 1 && !has(t.name, argv[1])) continue;
        int before = failures;
        Str note;
        try { t.run(); } catch (const Skip &s) { note = "skipped: " + s.why; } catch (const std::exception &e) { failures++; std::cout << "    an error: " << e.what() << std::endl; }
        std::cout << t.name << " … " << (failures > before ? "FAILED" : note.empty() ? "ok" : note) << std::endl;
    }
    remove_tree(TMP);
    std::cout << (failures ? "FAILED" : "OK") << std::endl;
    return failures ? 1 : 0;
}
#define TESTS int main(int argc, char **argv) { return run_tests(argc, argv); }
