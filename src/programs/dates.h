/* Days, times and time zones, and rules for repeating.  They behave as Python's datetime and
 * zoneinfo and as dateutil, down to the hours that a change of the clocks leaves out or repeats. */
#pragma once
#include "base.h"
#include <climits>
#include <ctime>

/* An error by the name Python gives it: some are expected, others are not. */
struct Fault : Trouble {
    enum Kind { VALUE, OVERFLOWS, TYPE, KEY, INDEX, ZERO, OTHER } kind;
    Fault(Kind k, const Str &m) : Trouble(m), kind(k) {}
};

/* Lengths of time and moments are counted in millionths of a second. */
constexpr int64_t SECOND = 1000000, MINUTE = 60 * SECOND, HOUR = 60 * MINUTE, DAY = 24 * HOUR;
inline int64_t div_floor(int64_t a, int64_t b) { if (!b) throw Fault(Fault::ZERO, "integer division or modulo by zero"); int64_t q = a / b; return q - (a % b && (a < 0) != (b < 0)); }
inline int64_t mod_floor(int64_t a, int64_t b) { return a - div_floor(a, b) * b; }

bool leap(int64_t year);
int days_in(int64_t year, int month);

struct Date {
    int o = 1;                                                  // days, the first of January of the year 1 being 1
    Date() = default;
    explicit Date(int64_t ordinal);
    Date(int64_t y, int64_t m, int64_t d);
    void parts(int &y, int &m, int &d) const;
    int year() const { int y, m, d; parts(y, m, d); return y; }
    int month() const { int y, m, d; parts(y, m, d); return m; }
    int day() const { int y, m, d; parts(y, m, d); return d; }
    int weekday() const { return (o + 6) % 7; }                 // 0 is Monday
    Date with_day(int d) const { return Date(year(), month(), d); }
    Date operator+(int64_t n) const { return plus(n); }
    Date operator-(int64_t n) const { return plus(-n); }
    int operator-(Date b) const { return o - b.o; }
    auto operator<=>(const Date &) const = default;
    Str text(const char *format) const;                         // strftime()
    Str iso() const;
private:
    Date plus(int64_t n) const;
};

struct Zone {
    virtual ~Zone() = default;
    virtual Str key() const { return ""; }                      // the name in the system's list
    virtual int64_t offset(int64_t wall, int fold) const = 0;
    virtual int64_t dst(int64_t wall, int fold) const { return 0; }
    virtual void from_utc(int64_t utc, int64_t &wall, int &fold) const = 0;
};
using ZoneP = std::shared_ptr<const Zone>;
extern const ZoneP UTC;
ZoneP system_zone(const Str &key);                              // null if there is none by that name
ZoneP computer_zone();                                          // whatever the C library takes the time to be
ZoneP described_zone(const Str &vtimezone, const Str &tzid);    // from the lines of a VTIMEZONE; throws Fault, null if it has another name

/* A date, or a date and time, on the clock of a zone if it has one. */
struct When {
    bool is_day = true;
    int64_t us = 0;                                             // since the beginning of the year 1, on the wall clock
    ZoneP zone;
    int fold = 0;                                               // the second time an hour comes
    When() = default;
    When(Date d) : us((int64_t)(d.o - 1) * DAY) {}
    When(Date d, int64_t time, ZoneP z = nullptr) : is_day(false), us((int64_t)(d.o - 1) * DAY + time), zone(std::move(z)) {}
    static When naive(int64_t us) { When w; w.is_day = false; w.us = us; return w; }
    Date date() const { return Date(div_floor(us, DAY) + 1); }
    int64_t time() const { return mod_floor(us, DAY); }
    int hour() const { return (int)(time() / HOUR); }
    int minute() const { return (int)(time() / MINUTE % 60); }
    When with_zone(ZoneP z) const { When w = *this; w.zone = std::move(z); return w; }
    int64_t offset() const;
    When in(const ZoneP &z) const;                              // astimezone()
    When operator+(int64_t by) const;                           // on the wall clock; to a date only whole days count
    When operator-(int64_t by) const { return *this + -by; }
    int64_t operator-(const When &b) const;
    int64_t stamp() const;                                      // seconds since 1970, whole ones
    Str text(const char *format) const;
    Str str() const;                                            // str() in Python
    bool operator==(const When &b) const;
    bool operator<(const When &b) const { return order(b) < 0; }
    bool operator>(const When &b) const { return order(b) > 0; }
    bool operator<=(const When &b) const { return order(b) <= 0; }
    bool operator>=(const When &b) const { return order(b) >= 0; }
private:
    int order(const When &b) const;
};
When now_in(const ZoneP &z);

/* int(): any size, but what is beyond 2^40 is cut there. */
std::optional<int64_t> whole_number(View s);

/* dateutil.parser: a date as people write it; what is not said is taken from another moment. Throws Fault. */
struct Read { int64_t us; bool aware; };
Read read_date_text(View text, bool dayfirst, int64_t otherwise);

/* dateutil.rrule: moments on a wall clock, one after the other. */
namespace rules {
struct Source { virtual ~Source() = default; virtual bool next(int64_t &us) = 0; };
std::unique_ptr<Source> parse(View text, std::optional<int64_t> start, bool compatible = false, bool ignoretz = false);
Vec<int64_t> between(Source &s, int64_t after, int64_t before);         // both included
}
