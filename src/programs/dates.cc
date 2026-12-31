/* Days, times and time zones, and rules for repeating.  See dates.h.  The rules and the reading of dates
 * follow dateutil line by line, with its peculiarities, as events must fall on the days they always did. */
#include "dates.h"

#include <cstring>
#include <mutex>
#include <numeric>
#include <sys/time.h>

using K = Fault;

/* ---- days ---- */
static const int BEFORE[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365 };
constexpr int LAST = 3652059, EPOCH = 719163;                   // 9999-12-31 and 1970-01-01

bool leap(int64_t y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
int days_in(int64_t y, int m)
{
    if (m < 1 || m > 12) throw K(K::VALUE, fmt("bad month number %d; must be 1-12", m));
    return BEFORE[m] - BEFORE[m - 1] + (m == 2 && leap(y));
}
static int64_t before_year(int64_t y) { y--; return y * 365 + div_floor(y, 4) - div_floor(y, 100) + div_floor(y, 400); }

Date::Date(int64_t n)
{
    if (n < 1) throw K(K::VALUE, "ordinal must be >= 1");
    if (n > LAST) throw K(K::VALUE, "year 10000 is out of range");
    o = (int)n;
}

Date::Date(int64_t y, int64_t m, int64_t d)
{
    for (auto x : { y, m, d }) if (x > INT_MAX || x < INT_MIN) throw K(K::OVERFLOWS, "Python int too large to convert to C int");
    if (y < 1 || y > 9999) throw K(K::VALUE, fmt("year %d is out of range", y));
    if (m < 1 || m > 12) throw K(K::VALUE, "month must be in 1..12");
    if (d < 1 || d > days_in(y, (int)m)) throw K(K::VALUE, "day is out of range for month");
    o = (int)(before_year(y) + BEFORE[m - 1] + (m > 2 && leap(y)) + d);
}

Date Date::plus(int64_t n) const
{
    n += o;
    if (n < 1 || n > LAST) throw K(K::OVERFLOWS, "date value out of range");
    return Date(n);
}

void Date::parts(int &y, int &m, int &d) const
{
    int n = o - 1, n400 = n / 146097; n %= 146097;
    int n100 = n / 36524; n %= 36524;
    int n4 = n / 1461; n %= 1461;
    int n1 = n / 365; n %= 365;
    y = n400 * 400 + n100 * 100 + n4 * 4 + n1 + 1;
    if (n1 == 4 || n100 == 4) { y--; m = 12; d = 31; return; }
    bool l = n1 == 3 && (n4 != 24 || n100 == 3);
    for (m = 1; n >= BEFORE[m] + (m > 1 && l); m++);
    d = n - BEFORE[m - 1] - (m > 2 && l) + 1;
}

static Str clock_text(const char *f, Date day, int64_t time)
{
    struct tm t = {};
    int y, m, d;
    day.parts(y, m, d);
    t.tm_year = y - 1900; t.tm_mon = m - 1; t.tm_mday = d; t.tm_wday = (day.weekday() + 1) % 7; t.tm_yday = (int)(day.o - before_year(y)) - 1;
    t.tm_hour = (int)(time / HOUR); t.tm_min = (int)(time / MINUTE % 60); t.tm_sec = (int)(time / SECOND % 60); t.tm_isdst = -1;
    char b[512];
    size_t n = strftime(b, sizeof b, f, &t);
    return valid(View(b, n));
}
Str Date::text(const char *f) const { return clock_text(f, *this, 0); }
Str Date::iso() const { int y, m, d; parts(y, m, d); return fmt("%04d-%02d-%02d", y, m, d); }

/* ---- moments ---- */
static void in_range(int64_t us) { if (us < 0 || us >= (int64_t)LAST * DAY) throw K(K::OVERFLOWS, "date value out of range"); }

int64_t When::offset() const { return zone ? zone->offset(us, fold) : 0; }

When When::in(const ZoneP &z) const
{
    if (z == zone) return *this;
    int64_t u = us - offset();
    in_range(u);
    When w = *this;
    w.zone = z; z->from_utc(u, w.us, w.fold); in_range(w.us);
    return w;
}

When When::operator+(int64_t by) const
{
    When w = *this;
    if (is_day) { w.us = When(date() + div_floor(by, DAY)).us; return w; }
    w.us += by; w.fold = 0; in_range(w.us);
    return w;
}

int64_t When::operator-(const When &b) const
{
    if (!is_day && !b.is_day && !zone != !b.zone) throw K(K::TYPE, "can't subtract offset-naive and offset-aware datetimes");
    return zone == b.zone ? us - b.us : us - offset() - (b.us - b.offset());
}

int When::order(const When &b) const
{
    if (is_day != b.is_day) throw K(K::TYPE, is_day ? "'<' not supported between instances of 'datetime.date' and 'datetime.datetime'" : "'<' not supported between instances of 'datetime.datetime' and 'datetime.date'");
    int64_t x = us, y = b.us;
    if (zone != b.zone) {
        if (!zone || !b.zone) throw K(K::TYPE, "can't compare offset-naive and offset-aware datetimes");
        x -= offset(); y -= b.offset();
    }
    return x < y ? -1 : x > y;
}

/* Two clocks never agree about a time that one of them skips or shows twice. */
bool When::operator==(const When &b) const
{
    if (is_day != b.is_day) return false;
    if (zone == b.zone) return us == b.us;
    if (!zone || !b.zone) return false;
    auto odd = [](const When &w) { return w.zone->offset(w.us, 0) != w.zone->offset(w.us, 1); };
    return us - offset() == b.us - b.offset() && !odd(*this) && !odd(b);
}

int64_t When::stamp() const { return (us - offset()) / SECOND - (int64_t)(EPOCH - 1) * 86400; }
Str When::text(const char *f) const { return clock_text(f, date(), time()); }

Str When::str() const
{
    Str s = date().iso();
    if (is_day) return s;
    s += fmt(" %02d:%02d:%02d", hour(), minute(), time() / SECOND % 60);
    if (time() % SECOND) s += fmt(".%06d", time() % SECOND);
    if (!zone) return s;
    int64_t o = offset() / SECOND, a = std::abs(o);
    s += fmt("%s%02d:%02d", o < 0 ? "-" : "+", a / 3600, a / 60 % 60);
    return a % 60 ? s + fmt(":%02d", a % 60) : s;
}

When now_in(const ZoneP &z) { return When::naive((int64_t)(EPOCH - 1) * DAY + g_get_real_time()).with_zone(UTC).in(z); }

/* ---- time zones ---- */
struct Greenwich : Zone {
    int64_t offset(int64_t, int) const override { return 0; }
    void from_utc(int64_t utc, int64_t &wall, int &fold) const override { wall = utc; fold = 0; }
};
const ZoneP UTC = std::make_shared<Greenwich>();

/* A file of the system's zoneinfo, as Python's zoneinfo reads it. */
struct Change {                                                 // a day in a rule such as M3.2.0/2
    char kind = 0;
    int m = 0, w = 0, d = 0;
    int64_t at = 7200;
    int64_t in(int year) const                                  // seconds since 1970 on the wall clock
    {
        int64_t first = before_year(year) + 1 - EPOCH;
        if (kind == 'J') return (first - 1 + d + (d >= 59 + 1 && leap(year))) * 86400 + at;
        if (kind != 'M') return (first + d) * 86400 + at;
        Date one(year, m, 1);
        int day = (int)mod_floor(d - (one.weekday() + 1), 7) + 1 + (w - 1) * 7;
        if (day > days_in(year, m)) day -= 7;
        return (int64_t)(one.o + day - 1 - EPOCH) * 86400 + at;
    }
};
struct ZoneFile : Zone {
    Str name;
    Vec<int64_t> turns, local[2];
    Vec<int> kinds, shift;                                      // for each turn, which kind; and for each kind how far from UTC
    int first = 0;                                              // before the first turn
    bool rule = false;                                          // after the last one: summer time by a rule, or always the same
    int std_ = 0, dst_ = 0;
    Change start, end;

    Str key() const override { return name; }
    static int64_t seconds(int64_t us) { return div_floor(us, SECOND) - (int64_t)(EPOCH - 1) * 86400; }
    static int year(int64_t us) { return Date(div_floor(us, DAY) + 1).year(); }

    int64_t offset(int64_t wall, int fold) const override
    {
        int64_t ts = seconds(wall);
        auto &lt = local[fold];
        if (!lt.empty() && ts < lt[0]) return first * SECOND;
        if (!lt.empty() && ts <= lt.back()) return shift[kinds[std::upper_bound(lt.begin(), lt.end(), ts) - lt.begin() - 1]] * SECOND;
        if (!rule) return std_ * SECOND;
        int y = year(wall), more = dst_ - std_;
        int64_t a = start.in(y), b = end.in(y);
        if (fold == (more >= 0)) b -= more; else a += more;
        return (a < b ? a <= ts && ts < b : !(b <= ts && ts < a)) ? dst_ * SECOND : std_ * SECOND;
    }

    void from_utc(int64_t utc, int64_t &wall, int &fold) const override
    {
        int64_t ts = seconds(utc), o;
        size_t n = turns.size();
        fold = 0;
        if (n && ts < turns[0]) o = first;
        else {
            size_t i = std::upper_bound(turns.begin(), turns.end(), ts) - turns.begin();
            if ((!n || ts > turns.back()) && rule) {
                int y = year(utc), more = dst_ - std_;
                int64_t a = start.in(y) - std_, b = end.in(y) - dst_;
                o = (a < b ? a <= ts && ts < b : !(b <= ts && ts < a)) ? dst_ : std_;
                int64_t from = more > 0 ? b : a;
                fold = from <= ts && ts < from + std::abs(more);
            } else o = !n || ts > turns.back() ? std_ : shift[kinds[i - 1]];                // the text at the end of the file has the last word
            if (n && (i > 1 ? shift[kinds[i - 2]] : first) - o > ts - turns[i - 1]) fold = 1;
        }
        wall = utc + o * SECOND;
    }

    static int hours(const Match &m, size_t from) { return (int)(to_int(m[from]).value_or(0) * 3600 + to_int(m[from + 1]).value_or(0) * 60 + to_int(m[from + 2]).value_or(0)); }

    bool read(const Str &b)
    {
        size_t at = 0;
        auto four = [&](size_t p) { return (int32_t)((uint32_t)(unsigned char)b[p] << 24 | (unsigned char)b[p + 1] << 16 | (unsigned char)b[p + 2] << 8 | (unsigned char)b[p + 3]); };
        int64_t count[6];
        auto head = [&] {
            if (b.size() < at + 44 || b.compare(at, 4, "TZif")) return false;
            for (int i = 0; i < 6; i++) if ((count[i] = four(at + 20 + i * 4)) < 0) return false;       // utc, standard, leaps, turns, kinds, letters
            at += 44;
            return true;
        };
        if (!head()) return false;
        bool wide = b[4] != 0;
        if (wide) { at += count[3] * 5 + count[4] * 6 + count[5] + count[2] * 8 + count[1] + count[0]; if (!head()) return false; }
        size_t size = wide ? 8 : 4, n = count[3], k = count[4];
        if (b.size() < at + n * (size + 1) + k * 6 + count[5] + count[2] * (size + 4) + count[1] + count[0]) return false;
        for (size_t i = 0; i < n; i++) { size_t p = at + i * size; turns.push_back(wide ? (int64_t)((uint64_t)(uint32_t)four(p) << 32 | (uint32_t)four(p + 4)) : four(p)); }
        for (size_t i = 0; i < n; i++) { kinds.push_back((unsigned char)b[at + n * size + i]); if (kinds.back() >= (int)k) return false; }
        at += n * (size + 1);
        int calm = -1;
        for (size_t i = 0; i < k; i++) { shift.push_back(four(at + i * 6)); if (!b[at + i * 6 + 4] && calm < 0) calm = (int)i; }
        if (!k) return false;
        first = calm >= 0 ? shift[calm] : n ? shift[kinds[0]] : 0;
        for (int f = 0; f < 2; f++) for (size_t i = 0; i < n; i++) {
            int x = i ? shift[kinds[i - 1]] : shift[0], y = shift[kinds[i]];
            local[f].push_back(turns[i] + (f ? std::min(x, y) : std::max(x, y)));
        }
        std_ = n ? shift[kinds[n - 1]] : shift[k - 1];
        if (!wide) return true;
        at += k * 6 + count[5] + count[2] * 12 + count[1] + count[0];
        size_t e = b.find('\n', at + 1);
        if (at >= b.size() || b[at] != '\n' || e == Str::npos) return false;
        Str tz = b.substr(at + 1, e - at - 1);
        if (tz.empty()) return true;
        static const Re form("([^<0-9:.+-]+|<[a-zA-Z0-9+-]+>)(?:([+-]?)(\\d{1,3})(?::(\\d{2})(?::(\\d{2}))?)?(?:([^0-9:.+-]+|<[a-zA-Z0-9+-]+>)(?:([+-]?)(\\d{1,3})(?::(\\d{2})(?::(\\d{2}))?)?)?)?)?");
        auto cut_ = partition(tz, ",");
        auto m = form.full(cut_.a);
        if (!m) return false;
        std_ = m[2] == "-" ? hours(m, 3) : -hours(m, 3);
        if (!m.took(6)) return cut_.sep.empty();
        dst_ = m.took(8) ? m[7] == "-" ? hours(m, 8) : -hours(m, 8) : std_ + 3600;
        auto days = partition(cut_.b, ",");
        if (cut_.sep.empty() || days.sep.empty()) return false;
        rule = turn(days.a, start) && turn(days.b, end);
        return rule;
    }

    static bool turn(const Str &s, Change &c)
    {
        static const Re by_week("M(\\d{1,2})\\.(\\d).(\\d)"), by_day("(J?)(\\d+)"), hour("([+-])?(\\d{1,3})(?::(\\d{2})(?::(\\d{2}))?)?");
        auto p = partition(s, "/");
        if (auto m = by_week.full(p.a)) { c.kind = 'M'; c.m = (int)*to_int(m[1]); c.w = (int)*to_int(m[2]); c.d = (int)*to_int(m[3]); if (c.m < 1 || c.m > 12 || c.w < 1 || c.w > 5 || c.d > 6) return false; }
        else if (auto m = by_day.full(p.a)) { c.kind = m[1].empty() ? 'D' : 'J'; c.d = (int)to_int(m[2]).value_or(999); if (c.d > 365 || (c.kind == 'J' && !c.d)) return false; }
        else return false;
        if (p.sep.empty()) return true;
        auto m = hour.full(p.b);
        if (!m || *to_int(m[2]) > 167) return false;
        c.at = m[1] == "-" ? -hours(m, 2) : hours(m, 2);
        return true;
    }
};

ZoneP system_zone(const Str &key)
{
    static std::mutex lock;
    static std::map<Str, ZoneP> known;
    std::lock_guard<std::mutex> l(lock);
    auto i = known.find(key);
    if (i != known.end()) return i->second;
    ZoneP z;
    Str plain = norm_path(key);                                 // kept: g_str_has_prefix is a macro that holds on to the text
    if (!key.empty() && key[0] != '/' && !has(key, View("\0", 1)) && length(plain) == length(key) && plain != ".." && !g_str_has_prefix(plain.c_str(), "../"))
        for (auto *d : { "/usr/share/zoneinfo", "/usr/lib/zoneinfo", "/usr/share/lib/zoneinfo", "/etc/zoneinfo" }) {
            if (!is_file(path_join(d, key))) continue;
            auto f = std::make_shared<ZoneFile>();
            f->name = key;
            try { if (f->read(read_file(path_join(d, key)))) z = f; } catch (const Trouble &) {}
            break;
        }
    if (known.size() > 500) known.clear();                      // nobody has events in as many zones
    return known[key] = z;
}

/* What the zones of dateutil have in common: working out local time from the two offsets. */
struct Loose : Zone {
    virtual bool twice(int64_t wall) const { return offset(wall, 0) != offset(wall, 1); }
    void from_utc(int64_t utc, int64_t &wall, int &fold) const override
    {
        int64_t d = offset(utc, 0) - dst(utc, 0);
        wall = utc + d + dst(utc + d, 1);
        fold = twice(wall) && wall - utc == d;
    }
};

/* The computer's two offsets from UTC and their names, as Python's time module works them out: from this January and July. */
struct Seasons {
    int64_t std_, dst_;
    Str names[2];
    Seasons()
    {
        constexpr time_t YEAR = 31557600;
        time_t t = time(nullptr) / YEAR * YEAR;
        struct tm a, b;
        tzset(); localtime_r(&t, &a); t += YEAR / 2; localtime_r(&t, &b);
        if (a.tm_gmtoff > b.tm_gmtoff) std::swap(a, b);         // south of the equator
        std_ = a.tm_gmtoff; dst_ = b.tm_gmtoff; names[0] = a.tm_zone; names[1] = b.tm_zone;
    }
};
static const Seasons &seasons() { static const Seasons s; return s; }

/* The C library's idea of local time, for a computer whose zone has no name. */
struct Computer : Loose {
    int64_t std_ = seasons().std_, dst_ = seasons().dst_;
    int summer(int64_t wall) const { time_t t = (time_t)(ZoneFile::seconds(wall) - std_); struct tm m; localtime_r(&t, &m); return m.tm_isdst; }
    bool twice(int64_t wall) const override { int s = summer(wall); return !s && s != summer(wall - (dst_ - std_) * SECOND); }
    bool is_dst(int64_t wall, int fold) const { return std_ != dst_ && (twice(wall) ? !fold : summer(wall)); }
    int64_t offset(int64_t wall, int fold) const override { return (is_dst(wall, fold) ? dst_ : std_) * SECOND; }
    int64_t dst(int64_t wall, int fold) const override { return is_dst(wall, fold) ? (dst_ - std_) * SECOND : 0; }
};
ZoneP computer_zone() { return std::make_shared<Computer>(); }

/* A zone described in a calendar. */
struct Part {
    int64_t from, to;
    bool summer;
    std::unique_ptr<rules::Source> when;
    Vec<int64_t> seen;
    bool all = false;
    std::optional<int64_t> before(int64_t t)
    {
        while (!all && (seen.empty() || seen.back() <= t)) { int64_t x; if (when->next(x)) seen.push_back(x); else all = true; }
        auto i = std::upper_bound(seen.begin(), seen.end(), t);
        if (i == seen.begin()) return {};
        return *(i - 1);
    }
};
struct Parts_ { Vec<std::unique_ptr<Part>> v; std::mutex lock; };
struct Described : Loose {
    std::shared_ptr<Parts_> parts;
    explicit Described(std::shared_ptr<Parts_> p) : parts(std::move(p)) {}
    const Part &at(int64_t wall, int fold) const
    {
        auto &v = parts->v;
        if (v.size() == 1) return *v[0];
        std::lock_guard<std::mutex> l(parts->lock);
        std::optional<int64_t> last;
        Part *found = nullptr;
        for (auto &p : v) {
            auto t = p->before(p->to < p->from && fold ? wall - (p->to - p->from) : wall);
            if (t && (!last || *last < *t)) { last = t; found = p.get(); }
        }
        if (found) return *found;
        for (auto &p : v) if (!p->summer) return *p;
        throw K(K::TYPE, "'_tzicalvtzcomp' object is not subscriptable");
    }
    int64_t offset(int64_t wall, int fold) const override
    {
        int64_t o = at(wall, fold).to;
        if (std::abs(o) >= DAY) throw K(K::VALUE, "offset must be a timedelta strictly between -timedelta(hours=24) and timedelta(hours=24).");
        return o;
    }
    int64_t dst(int64_t wall, int fold) const override { auto &p = at(wall, fold); return p.summer ? p.to - p.from : 0; }
};

static int64_t read_offset(View text)
{
    Str s = strip(text);
    if (s.empty()) throw K(K::VALUE, "empty offset");
    int sign = s[0] == '-' ? -1 : 1;
    if (s[0] == '+' || s[0] == '-') s = s.substr(1);
    int64_t n = length(s), v = 0;
    if (n != 4 && n != 6) throw K(K::VALUE, "invalid offset: " + s);
    for (int i = 0, by = 3600; i < n; i += 2, by /= 60) { auto x = whole_number(cut(s, i, i + 2)); if (!x) throw K(K::VALUE, "invalid literal for int()"); v += *x * by; }
    return v * sign * SECOND;
}

static std::map<Str, std::shared_ptr<Parts_>> read_zones(View text)
{
    auto bad = [](const Str &m) { throw K(K::VALUE, m); };
    Strs lines;
    for (auto &l : lines_of(text)) {
        Str r = rstrip(l);
        if (r.empty()) continue;
        if (!lines.empty() && r[0] == ' ') lines.back() += r.substr(1); else lines.push_back(l);
    }
    if (lines.empty()) bad("empty string");
    std::map<Str, std::shared_ptr<Parts_>> out;
    Str tzid, kind;
    auto parts = std::make_shared<Parts_>();
    bool inside = false, start = false;
    std::optional<int64_t> from, to;
    Strs rule;
    for (auto &l : lines) {
        auto p = partition(l, ":");
        if (p.sep.empty()) bad("not enough values to unpack (expected 2, got 1)");
        Strs parms = split(p.a, ";");
        Str name = upper(parms[0]), value = p.b;
        parms.erase(parms.begin());
        if (!inside) { if (name == "BEGIN" && value == "VTIMEZONE") { tzid = ""; parts = std::make_shared<Parts_>(); inside = true; } continue; }
        if (name == "BEGIN") {
            if (value != "STANDARD" && value != "DAYLIGHT") bad("unknown component: " + value);
            kind = value; start = false; from = to = {}; rule.clear();
        } else if (name == "END") {
            if (value == "VTIMEZONE") {
                if (!kind.empty()) bad("component not closed: " + kind);
                if (tzid.empty()) bad("mandatory TZID not found");
                if (parts->v.empty()) bad("at least one component is needed");
                out[tzid] = parts; inside = false;
            } else if (value == kind) {
                if (!start) bad("mandatory DTSTART not found");
                if (!from || !to) bad("mandatory TZOFFSETFROM not found");
                auto c = std::make_unique<Part>();
                c->from = *from; c->to = *to; c->summer = kind == "DAYLIGHT"; c->when = rules::parse(join("\n", rule), {}, true, true);
                parts->v.push_back(std::move(c)); kind = "";
            } else bad("invalid component end: " + value);
        } else if (!kind.empty()) {
            if (name == "DTSTART") { for (auto &x : parms) if (x != "VALUE=DATE-TIME") bad("Unsupported DTSTART param in VTIMEZONE: " + x); rule.push_back(l); start = true; }
            else if (name == "RRULE" || name == "RDATE" || name == "EXRULE" || name == "EXDATE") rule.push_back(l);
            else if (name == "TZOFFSETFROM" || name == "TZOFFSETTO" || name == "TZNAME") {
                if (!parms.empty()) bad("unsupported " + name + " parm: " + parms[0]);
                if (name == "TZOFFSETFROM") from = read_offset(value); else if (name == "TZOFFSETTO") to = read_offset(value);
            } else if (name != "COMMENT") bad("unsupported property: " + name);
        } else if (name == "TZID") { if (!parms.empty()) bad("unsupported TZID parm: " + parms[0]); tzid = value; }
        else if (name != "TZURL" && name != "LAST-MODIFIED" && name != "COMMENT") bad("unsupported property: " + name);
    }
    return out;
}

/* Each call makes a new zone, as two times are only compared on the wall clock if their zone is one and the same. What was read is kept. */
ZoneP described_zone(const Str &text, const Str &tzid)
{
    static std::mutex lock;
    static std::map<Str, std::map<Str, std::shared_ptr<Parts_>>> known;
    std::lock_guard<std::mutex> l(lock);
    auto i = known.find(text);
    if (i == known.end()) { if (known.size() > 100) known.clear(); i = known.emplace(text, read_zones(text)).first; }
    auto z = i->second.find(tzid);
    return z == i->second.end() ? nullptr : std::make_shared<Described>(z->second);
}

/* ---- numbers ---- */
std::optional<int64_t> whole_number(View text)
{
    auto v = chars(strip(text));
    size_t i = 0;
    bool minus = !v.empty() && v[0] == '-', digit = false;
    if (!v.empty() && (v[0] == '+' || v[0] == '-')) i++;
    if (i >= v.size() || v.size() - i > 4300) return {};
    int64_t n = 0;
    for (; i < v.size(); i++) {
        if (v[i] == '_' && digit && i + 1 < v.size()) { digit = false; continue; }
        if (!g_unichar_isdigit(v[i])) return {};
        n = std::min<int64_t>(n * 10 + g_unichar_digit_value(v[i]), 1LL << 40); digit = true;
    }
    return minus ? -n : n;
}

/* ---- dates as people write them ---- */
namespace {
struct Number {                                                 // Decimal: 10 or 10.25
    int64_t whole = 0;
    Str rest;
    bool more() const { return rest.find_first_not_of('0') != Str::npos; }
    int sixtieths() const { __int128 a = 0, b = 1; for (size_t i = 0; i < rest.size() && i < 30; i++) { a = a * 10 + (rest[i] - '0'); b *= 10; } return (int)(a * 60 / b); }
};

std::optional<Number> decimal(const Str &t)
{
    size_t dot = t.find('.');
    Str a = t.substr(0, dot), b = dot == Str::npos ? "" : t.substr(dot + 1);
    for (auto &s : { a, b }) for (char c : s) if (!g_ascii_isdigit(c)) return {};
    if (a.empty() && b.empty()) return {};
    return Number{ a.empty() ? 0 : *whole_number(a), b };
}

Strs tokens(View text)
{
    Vec<gunichar> in;
    for (auto c : chars(text)) if (c) in.push_back(g_unichar_isdigit(c) ? '0' + g_unichar_digit_value(c) : c);
    Strs out;
    for (size_t i = 0; i < in.size();) {
        auto word = [&](size_t k) { return (bool)g_unichar_isalpha(in[k]); };
        auto num = [&](size_t k) { return in[k] < 128 && g_ascii_isdigit(in[k]); };
        Str t = utf8(in[i]);
        if (!word(i) && !num(i)) { out.push_back(g_unichar_isspace(in[i]) || (in[i] >= 0x1c && in[i] <= 0x1f) || in[i] == 11 || in[i] == 0x85 ? " " : t); i++; continue; }
        enum { WORD, NUM, WORDS, NUMS } state = word(i) ? WORD : NUM;
        bool letters = false;
        for (i++; i < in.size(); i++) {
            gunichar c = in[i];
            if (state == WORD) { letters = true; if (word(i)); else if (c == '.') state = WORDS; else break; }
            else if (state == NUM) { if (num(i)); else if (c == '.' || (c == ',' && length(t) >= 2)) state = NUMS; else break; }
            else if (state == WORDS) { letters = true; if (c == '.' || word(i)); else if (num(i) && t.back() == '.') state = NUMS; else break; }
            else { if (c == '.' || num(i)); else if (word(i) && t.back() == '.') state = WORDS; else break; }
            t += utf8(c);
        }
        if ((state == WORDS || state == NUMS) && (letters || std::count(t.begin(), t.end(), '.') > 1 || t.back() == '.' || t.back() == ',')) {
            Str now;                                            // the dots only parted it
            for (char c : t) if (c == '.' || c == ',') { if (!now.empty()) out.push_back(now); out.push_back(Str(1, c)); now.clear(); } else now += c;
            if (!now.empty()) out.push_back(now);
            continue;
        }
        if (state == NUMS && !has(t, ".")) t = swap_all(t, ",", ".");
        out.push_back(t);
    }
    return out;
}

struct Reader {
    using Int = std::optional<int64_t>;
    Strs l;
    bool dayfirst;
    Vec<int64_t> ymd;
    int yi = -1, mi = -1, di = -1;
    bool century = false;
    Int year, month, day, weekday, hour, minute, second, micro, offset;
    std::optional<Str> zone;
    int this_year;

    [[noreturn]] static void no() { throw K(K::VALUE, "Unknown string format"); }
    static int64_t whole(const Str &s) { auto v = whole_number(s); if (!v) no(); return *v; }
    const Str &tok(size_t i) const { if (i >= l.size()) throw K(K::INDEX, "list index out of range"); return l[i]; }
    static int find(const Str &s, const Vec<Strs> &names) { Str t = lower(s); for (size_t i = 0; i < names.size(); i++) if (has(names[i], t)) return (int)i; return -1; }
    static int a_weekday(const Str &s) { static const Vec<Strs> v{ { "mon", "monday" }, { "tue", "tuesday" }, { "wed", "wednesday" }, { "thu", "thursday" }, { "fri", "friday" }, { "sat", "saturday" }, { "sun", "sunday" } }; return find(s, v); }
    static int a_month(const Str &s)
    {
        static const Vec<Strs> v{ { "" }, { "jan", "january" }, { "feb", "february" }, { "mar", "march" }, { "apr", "april" }, { "may" }, { "jun", "june" }, { "jul", "july" }, { "aug", "august" }, { "sep", "sept", "september" }, { "oct", "october" }, { "nov", "november" }, { "dec", "december" } };
        return s.empty() ? -1 : find(s, v);
    }
    static int a_unit(const Str &s) { static const Vec<Strs> v{ { "h", "hour", "hours" }, { "m", "minute", "minutes" }, { "s", "second", "seconds" } }; return find(s, v); }
    static int a_half(const Str &s) { static const Vec<Strs> v{ { "am", "a" }, { "pm", "p" } }; return find(s, v); }
    static bool a_gap(const Str &s) { static const Vec<Strs> v{ { " ", ".", ",", ";", "-", "/", "'", "at", "on", "and", "ad", "m", "t", "of", "st", "nd", "rd", "th" } }; return find(s, v) >= 0; }
    static bool greenwich(const Str &s) { Str t = lower(s); return t == "utc" || t == "gmt" || t == "z"; }

    void put(int64_t v, char label)
    {
        ymd.push_back(v);
        int *i = label == 'Y' ? &yi : label == 'M' ? &mi : label == 'D' ? &di : nullptr;
        if (i) { if (*i >= 0) no(); *i = (int)ymd.size() - 1; }
    }
    void put(const Str &s, char label = 0) { if (all_digits(s) && s.size() > 2) { century = true; if (label && label != 'Y') no(); label = 'Y'; } put(whole(s), label); }
    void put(const Number &n) { bool big = n.whole > 100 || (n.whole == 100 && n.more()); if (big) century = true; put(n.whole, big ? 'Y' : 0); }

    bool may_be_day(const Number &n) const
    {
        if (di >= 0) return false;
        int most = mi < 0 ? 31 : days_in(yi < 0 ? 2000 : ymd[yi], (int)ymd[mi]);
        return n.whole >= 1 && (n.whole < most || (n.whole == most && !n.more()));
    }

    static int64_t half(int64_t h, int pm) { return h < 12 && pm == 1 ? h + 12 : h == 12 && pm == 0 ? 0 : h; }
    void minutes(const Number &n) { minute = n.whole; second = n.more() ? Int(n.sixtieths()) : Int(); }
    void seconds(const Str &s)
    {
        auto p = split(s, ".");
        if (p.size() > 2) no();
        if (p.size() == 1) { second = whole(s); micro = 0; return; }
        second = whole(p[0]); Str f = p[1] + "000000"; micro = whole(f.substr(0, 6));
    }

    int unit_at(size_t i) const
    {
        size_t n = l.size();
        if (i + 1 < n && a_unit(l[i + 1]) >= 0) return (int)i + 1;
        if (i + 2 < n && l[i + 1] == " " && a_unit(l[i + 2]) >= 0) return (int)i + 2;
        if (i > 0 && a_unit(l[i - 1]) >= 0) return (int)i - 1;
        if (i > 1 && i == n - 1 && l[i - 1] == " " && a_unit(l[i - 2]) >= 0) return (int)i - 2;
        return -1;
    }

    size_t number(size_t i)
    {
        const Str s = l[i];
        auto v = decimal(s);
        if (!v) no();
        size_t n = l.size(), len = s.size();
        int u;
        if (ymd.size() == 3 && (len == 2 || len == 4) && !hour && (i + 1 >= n || (l[i + 1] != ":" && a_unit(l[i + 1]) < 0))) {
            hour = whole(s.substr(0, 2)); if (len == 4) minute = whole(s.substr(2));
        } else if (len == 6 || (len > 6 && s.find('.') == 6)) {
            if (ymd.empty() && !has(s, ".")) { put(s.substr(0, 2)); put(s.substr(2, 2)); put(s.substr(4)); }
            else { hour = whole(s.substr(0, 2)); minute = whole(s.substr(2, 2)); seconds(s.substr(4)); }
        } else if (len == 8 || len == 12 || len == 14) {
            put(s.substr(0, 4), 'Y'); put(s.substr(4, 2)); put(s.substr(6, 2));
            if (len > 8) { hour = whole(s.substr(8, 2)); minute = whole(s.substr(10, 2)); if (len > 12) second = whole(s.substr(12)); }
        } else if ((u = unit_at(i)) >= 0) {
            int what = a_unit(l[u]) + (u < (int)i);
            if (what == 0) { hour = v->whole; if (v->more()) minute = v->sixtieths(); }
            else if (what == 1) minutes(*v);
            else if (what == 2) seconds(s);
            if (u > (int)i) i = u;
        } else if (i + 2 < n && l[i + 1] == ":") {
            hour = v->whole;
            auto x = decimal(l[i + 2]);
            if (!x) no();
            minutes(*x);
            if (i + 4 < n && l[i + 3] == ":") { seconds(l[i + 4]); i += 2; }
            i += 2;
        } else if (i + 1 < n && (l[i + 1] == "-" || l[i + 1] == "/" || l[i + 1] == ".")) {
            const Str sep = l[i + 1];
            put(s);
            if (i + 2 < n && !a_gap(l[i + 2])) {
                int m = a_month(l[i + 2]);
                if (all_digits(l[i + 2])) put(l[i + 2]); else if (m >= 0) put(m, 'M'); else no();
                if (i + 3 < n && l[i + 3] == sep) { m = a_month(tok(i + 4)); if (m >= 0) put(m, 'M'); else put(l[i + 4]); i += 2; }
                i++;
            }
            i++;
        } else if (i + 1 >= n || a_gap(l[i + 1])) {
            if (i + 2 < n && a_half(l[i + 2]) >= 0) { hour = half(v->whole, a_half(l[i + 2])); i++; } else put(*v);
            i++;
        } else if (a_half(l[i + 1]) >= 0 && v->whole < 24) { hour = half(v->whole, a_half(l[i + 1])); i++; }
        else if (may_be_day(*v)) put(*v);
        else no();
        return i;
    }

    bool a_zone(const Str &t, bool no_offset) const
    {
        if (!hour || zone || !no_offset || length(t) > 5) return false;
        return t == "z" || std::all_of(t.begin(), t.end(), [](char c) { return c >= 'A' && c <= 'Z'; });
    }

    int64_t full_year(int64_t y) const { if (y < 100) { y += this_year / 100 * 100; if (y >= this_year + 50) y -= 100; else if (y < this_year - 50) y += 100; } return y; }

    void words()
    {
        std::optional<int> pm;
        for (size_t i = 0; i < l.size(); i++) {
            const Str t = l[i], w = lower(t);
            if (w == "nan" || w == "inf" || w == "infinity") no();
            if (decimal(t)) { i = number(i); continue; }
            int k;
            if ((k = a_weekday(t)) >= 0) weekday = k;
            else if ((k = a_month(t)) >= 0) {
                put(k, 'M');
                if (i + 1 >= l.size()) continue;
                if (l[i + 1] == "-" || l[i + 1] == "/") {
                    const Str sep = l[i + 1];
                    put(tok(i + 2));
                    if (i + 3 < l.size() && l[i + 3] == sep) { put(tok(i + 4)); i += 2; }
                    i += 2;
                } else if (i + 4 < l.size() && l[i + 1] == " " && l[i + 3] == " " && lower(l[i + 2]) == "of") {
                    if (all_digits(l[i + 4])) put(std::to_string(full_year(whole(l[i + 4]))), 'Y');
                    i += 4;
                }
            } else if ((k = a_half(t)) >= 0) {
                if (!hour || *hour < 0 || *hour > 12) no();
                hour = half(*hour, k); pm = k;
            } else if (a_zone(t, !offset)) {
                zone = t; offset = t == "z" ? Int(0) : Int();
                if (i + 1 < l.size() && (l[i + 1] == "+" || l[i + 1] == "-")) { l[i + 1] = l[i + 1] == "+" ? "-" : "+"; offset = {}; if (greenwich(*zone)) zone = {}; }
            } else if (hour && (t == "+" || t == "-")) {
                int64_t n = length(tok(i + 1)), h, m = 0;
                if (n == 4) { h = whole(l[i + 1].substr(0, byte_at(l[i + 1], 2))); m = whole(cut(l[i + 1], 2)); }
                else if (i + 2 < l.size() && l[i + 2] == ":") { h = whole(l[i + 1]); m = whole(tok(i + 3)); i += 2; }
                else if (n <= 2) h = whole(l[i + 1]);
                else no();
                offset = (t == "+" ? 1 : -1) * (h * 3600 + m * 60);
                if (i + 5 < l.size() && a_gap(l[i + 2]) && l[i + 3] == "(" && l[i + 5] == ")" && length(l[i + 4]) >= 3 && a_zone(l[i + 4], true)) { zone = l[i + 4]; i += 4; }
                i++;
            } else if (!a_gap(t)) no();
        }
    }

    void sort_out()                                             // which number is the year, the month and the day
    {
        size_t n = ymd.size(), known = (yi >= 0) + (mi >= 0) + (di >= 0);
        auto &v = ymd;
        if ((n == known && n > 0) || (n == 3 && known == 2)) {
            if (n == 3 && known == 2) { int left = 3 - std::max(yi, 0) - std::max(mi, 0) - std::max(di, 0); (yi < 0 ? yi : mi < 0 ? mi : di) = left; }
            if (yi >= 0) year = v[yi];
            if (mi >= 0) month = v[mi];
            if (di >= 0) day = v[di];
            return;
        }
        auto as = [&](int y, int m, int d) { if (y >= 0) year = v[y]; if (m >= 0) month = v[m]; if (d >= 0) day = v[d]; };
        if (n > 3) no();
        if (n == 1 || (mi >= 0 && n == 2)) {
            int64_t other = v[0];
            if (mi >= 0) { month = v[mi]; other = v[mi ? mi - 1 : n - 1]; }
            if (n > 1 || mi < 0) (other > 31 ? year : day) = other;
        } else if (n == 2) {
            if (v[0] > 31) as(0, 1, -1); else if (v[1] > 31) as(1, 0, -1); else if (dayfirst && v[1] <= 12) as(-1, 1, 0); else as(-1, 0, 1);
        } else if (n == 3) {
            if (mi == 0) { if (v[1] > 31) as(1, 0, 2); else as(2, 0, 1); }
            else if (mi == 1) { if (v[0] > 31) as(0, 1, 2); else as(2, 1, 0); }
            else if (mi == 2) { if (v[1] > 31) as(1, 2, 0); else as(0, 2, 1); }
            else if (v[0] > 31 || yi == 0) { if (dayfirst && v[2] <= 12) as(0, 2, 1); else as(0, 1, 2); }
            else if (v[0] > 12 || (dayfirst && v[1] <= 12)) as(2, 1, 0);
            else as(2, 0, 1);
        }
    }

    Read run(View text, int64_t otherwise)
    {
        l = tokens(text);
        time_t t = time(nullptr);
        struct tm m;
        localtime_r(&t, &m); this_year = m.tm_year + 1900;
        try { words(); sort_out(); } catch (const Fault &) { no(); }
        if (year && !century) year = full_year(*year);
        if ((offset && !*offset && !zone) || (zone && (*zone == "Z" || *zone == "z"))) { zone = "UTC"; offset = 0; }
        else if (!(offset && !*offset) && zone && greenwich(*zone)) offset = 0;
        if (!year && !month && !day && !weekday && !hour && !minute && !second && !micro && !zone && !offset) throw K(K::VALUE, "String does not contain a date");
        Date base(otherwise / DAY + 1);
        int y, mo, d;
        base.parts(y, mo, d);
        int64_t Y = year.value_or(y), M = month.value_or(mo), D = day.value_or(d);
        if (!day) { if (M < 1 || M > 12) no(); D = std::min<int64_t>(D, days_in(Y, (int)M)); }
        Date on(Y, M, D);
        int64_t rest = otherwise % DAY, H = hour.value_or(rest / HOUR), N = minute.value_or(rest / MINUTE % 60), S = second.value_or(rest / SECOND % 60);
        for (auto x : { H, N, S }) if (x > INT_MAX) throw K(K::OVERFLOWS, "Python int too large to convert to C int");
        if (H > 23 || N > 59 || S > 59) no();
        if (weekday && !(day && *day)) on = on + (7 - on.weekday() + *weekday) % 7;
        bool aware = offset || (zone && (*zone == seasons().names[0] || *zone == seasons().names[1]));
        return { When(on, H * HOUR + N * MINUTE + S * SECOND + micro.value_or(rest % SECOND)).us, aware };
    }
};
}

Read read_date_text(View text, bool dayfirst, int64_t otherwise) { Reader r; r.dayfirst = dayfirst; return r.run(text, otherwise); }

/* ---- rules for repeating ---- */
namespace rules {
enum { YEARLY, MONTHLY, WEEKLY, DAILY, HOURLY, MINUTELY, SECONDLY };
static const char *FREQ[] = { "YEARLY", "MONTHLY", "WEEKLY", "DAILY", "HOURLY", "MINUTELY", "SECONDLY" }, *WEEK[] = { "MO", "TU", "WE", "TH", "FR", "SA", "SU" };
using Ints = Vec<int64_t>;

static void sorted(Ints &v) { std::sort(v.begin(), v.end()); v.erase(std::unique(v.begin(), v.end()), v.end()); }
static bool in(int64_t x, const Ints &v) { return std::find(v.begin(), v.end(), x) != v.end(); }
static int64_t place(int64_t i, int64_t size) { if (i < 0) i += size; if (i < 0 || i >= size) throw K(K::INDEX, "list index out of range"); return i; }

/* Every table is seven days longer than a year, for weeks that go on in the next one. */
struct Tables {
    int8_t month[2][373], day[2][373], back[2][373];
    int range[2][13];
    Tables()
    {
        for (int l = 0; l < 2; l++) {
            int i = 0;
            for (int m = 1; m <= 13; m++) {
                int most = m == 13 ? 31 : days_in(l ? 2000 : 2001, m);
                if (m < 13) range[l][m - 1] = i;
                for (int d = 1; d <= (m == 13 ? 7 : most); d++, i++) { month[l][i] = (int8_t)(m == 13 ? 1 : m); day[l][i] = (int8_t)d; back[l][i] = (int8_t)(d - most - 1); }
            }
            range[l][12] = 365 + l;
        }
    }
};
static const Tables TABLES;

static int easter(int64_t y)                                    // its place in all days
{
    int64_t g = y % 19, c = y / 100, h = (c - c / 4 - (8 * c + 13) / 25 + 19 * g + 15) % 30, i = h - (h / 28) * (1 - (h / 28) * (29 / (h + 1)) * ((21 - g) / 11)), j = (y + y / 4 + i + 2 - c + c / 4) % 7, p = i - j;
    return Date(y, 3 + (p + 26) / 30, 1 + (p + 27 + (p + 6) / 40) % 31).o;
}

struct Rule : Source {
    int freq = -1, wkst = 0;
    int64_t start = 0, interval = 1;
    std::optional<int64_t> count, until;
    bool until_aware = false;
    std::optional<Ints> setpos, bymonth, bymonthday, byyearday, byeaster, byweekno, byhour, byminute, bysecond;
    std::optional<Vec<std::pair<int, int64_t>>> byday;          // 0 for every one

    Ints plus, minus, weekdays;                                 // days of the month from its start and its end
    Vec<std::pair<int, int64_t>> nth;
    Ints times;                                                 // on each of the days
    int64_t year, month, day, hour, minute, second;
    int weekday;

    int64_t last_year = -1, last_month = -1;
    int leap_ = 0, year_len = 0, next_len = 0, year_at = 0, year_day = 0;
    Vec<char> week_mask, nth_mask, easter_mask;
    int of_week(int64_t i) const { return (int)((year_day + place(i, 385 - year_day)) % 7); }

    Vec<int> days;
    bool filtered = false, begun = false, over = false;
    Ints ready;
    size_t taken = 0;

    static Ints reach(int64_t start, const Ints &v, int64_t interval, int base)
    {
        Ints out;
        int64_t g = std::gcd(interval, (int64_t)base);
        for (auto n : v) if (g == 1 || mod_floor(n - start, g) == 0) out.push_back(n);
        if (out.empty()) throw K(K::VALUE, "Invalid rrule byxxx generates an empty set.");
        sorted(out);
        return out;
    }

    static int64_t clock(int64_t h, int64_t m, int64_t s)
    {
        for (auto x : { h, m, s }) if (x > INT_MAX || x < INT_MIN) throw K(K::OVERFLOWS, "signed integer is greater than maximum");
        if (h < 0 || h > 23) throw K(K::VALUE, "hour must be in 0..23");
        if (m < 0 || m > 59) throw K(K::VALUE, "minute must be in 0..59");
        if (s < 0 || s > 59) throw K(K::VALUE, "second must be in 0..59");
        return h * HOUR + m * MINUTE + s * SECOND;
    }

    void prepare(int64_t from, bool aware)
    {
        start = from - from % SECOND;
        Date d(start / DAY + 1);
        int y, m, dd;
        d.parts(y, m, dd);
        year = y; month = m; day = dd; weekday = d.weekday(); hour = start % DAY / HOUR; minute = start / MINUTE % 60; second = start / SECOND % 60;
        if (until && until_aware != aware) throw K(K::VALUE, "RRULE UNTIL values must be specified in UTC when DTSTART is timezone-aware");
        if (setpos) for (auto p : *setpos) if (!p || p < -366 || p > 366) throw K(K::VALUE, "bysetpos must be between 1 and 366, or between -366 and -1");
        if (!byweekno && !byyearday && !bymonthday && !byday && !byeaster) {
            if (freq == YEARLY) { if (!bymonth) bymonth = Ints{ month }; bymonthday = Ints{ day }; }
            else if (freq == MONTHLY) bymonthday = Ints{ day };
            else if (freq == WEEKLY) byday = Vec<std::pair<int, int64_t>>{ { weekday, 0 } };
        }
        for (auto *v : { &bymonth, &byyearday, &byweekno }) if (*v) sorted(**v);
        if (bymonthday) { sorted(*bymonthday); for (auto x : *bymonthday) if (x > 0) plus.push_back(x); else if (x < 0) minus.push_back(x); }
        if (byday) for (auto &x : *byday) { if (!x.second || freq > MONTHLY) weekdays.push_back(x.first); else nth.push_back(x); }
        sorted(weekdays); std::sort(nth.begin(), nth.end()); nth.erase(std::unique(nth.begin(), nth.end()), nth.end());
        auto unit = [&](std::optional<Ints> &v, int own, int64_t now, int base) {
            if (!v) { if (freq < own) v = Ints{ now }; } else if (freq == own) v = reach(now, *v, interval, base); else sorted(*v);
        };
        unit(byhour, HOURLY, hour, 24); unit(byminute, MINUTELY, minute, 60); unit(bysecond, SECONDLY, second, 60);
        if (freq < HOURLY) { for (auto h : *byhour) for (auto m : *byminute) for (auto s : *bysecond) times.push_back(clock(h, m, s)); std::sort(times.begin(), times.end()); }
    }

    Vec<int> months(int64_t m) const                            // the first day of a month and of the next, as Python cuts a list
    {
        auto end = [](int64_t i) { return std::clamp<int64_t>(i < 0 ? i + 13 : i, 0, 13); };
        Vec<int> v;
        for (int64_t i = end(m - 1); i < end(m + 1); i++) v.push_back(TABLES.range[leap_][i]);
        if (v.size() != 2) throw K(K::VALUE, fmt("not enough values to unpack (expected 2, got %d)", v.size()));
        return v;
    }

    void rebuild(int64_t y, int64_t m)
    {
        if (y != last_year) {
            Date one(y, 1, 1);
            leap_ = leap(y); year_len = 365 + leap_; next_len = 365 + leap(y + 1); year_at = one.o; year_day = one.weekday();
            week_mask.clear();
            if (byweekno && !byweekno->empty()) {
                auto &no = *byweekno;
                week_mask.assign(year_len + 7, 0);
                int firstw = (int)mod_floor(7 - year_day + wkst, 7), w1 = firstw, len;
                if (w1 >= 4) { w1 = 0; len = year_len + (int)mod_floor(year_day - wkst, 7); } else len = year_len - w1;
                int weeks = len / 7 + len % 7 / 4;
                auto mark = [&](int i) { for (int j = 0; j < 7; j++) { week_mask[place(i, (int64_t)week_mask.size())] = 1; i++; if (of_week(i) == wkst) break; } };
                for (auto n : no) {
                    if (n < 0) n += weeks + 1;
                    if (n <= 0 || n > weeks) continue;
                    int i = w1;
                    if (n > 1) { i = w1 + ((int)n - 1) * 7; if (w1 != firstw) i -= 7 - firstw; }
                    mark(i);
                }
                if (in(1, no)) { int i = w1 + weeks * 7; if (w1 != firstw) i -= 7 - firstw; if (i < year_len) mark(i); }
                if (w1) {
                    int last = -1;
                    if (!in(-1, no)) {
                        int d = Date(y - 1, 1, 1).weekday(), l1 = (int)mod_floor(7 - d + wkst, 7), llen = 365 + leap(y - 1);
                        last = l1 >= 4 ? 52 + (int)mod_floor(llen + mod_floor(d - wkst, 7), 7) / 4 : 52 + (int)mod_floor(year_len - w1, 7) / 4;
                    }
                    if (in(last, no)) for (int i = 0; i < w1; i++) week_mask[i] = 1;
                }
            }
        }
        if (!nth.empty() && (m != last_month || y != last_year)) {
            Vec<Vec<int>> ranges;
            if (freq == YEARLY) { if (bymonth && !bymonth->empty()) for (auto x : *bymonth) { m = x; ranges.push_back(months(x)); } else ranges.push_back({ 0, year_len }); }
            else if (freq == MONTHLY) ranges.push_back(months(m));
            if (!ranges.empty()) {
                nth_mask.assign(year_len, 0);
                for (auto &r : ranges) {
                    int64_t first = r[0], last = r[1] - 1;
                    for (auto &[wday, n] : nth) {
                        int64_t i;
                        if (n < 0) { i = last + (n + 1) * 7; i -= mod_floor(of_week(i) - wday, 7); }
                        else { i = first + (n - 1) * 7; i += mod_floor(7 - of_week(i) + wday, 7); }
                        if (first <= i && i <= last) nth_mask[i] = 1;
                    }
                }
            }
        }
        if (byeaster && !byeaster->empty()) {
            easter_mask.assign(year_len + 7, 0);
            int64_t at = easter(y) - year_at;
            for (auto o : *byeaster) easter_mask[place(at + o, (int64_t)easter_mask.size())] = 1;
        }
        last_year = y; last_month = m;
    }

    void day_set()
    {
        int from, to;
        if (freq == YEARLY) { from = 0; to = year_len; }
        else if (freq == MONTHLY) { auto r = months(month); from = r[0]; to = r[1]; }
        else {
            from = Date(year, month, day).o - year_at; to = from + 1;
            if (freq == WEEKLY) while (to < from + 7 && of_week(to) != wkst) to++;
        }
        days.clear(); filtered = false;
        auto *mo = TABLES.month[leap_], *md = TABLES.day[leap_], *mb = TABLES.back[leap_];
        for (int i = from; i < to; i++) {
            bool out = (bymonth && !bymonth->empty() && !in(mo[i], *bymonth)) || (!week_mask.empty() && !week_mask[i]) || (!weekdays.empty() && !in(of_week(i), weekdays))
                || (!nth_mask.empty() && !nth_mask[i]) || (!easter_mask.empty() && !easter_mask[i]) || ((!plus.empty() || !minus.empty()) && !in(md[i], plus) && !in(mb[i], minus));
            if (!out && byyearday && !byyearday->empty()) out = i < year_len ? !in(i + 1, *byyearday) && !in(i - year_len, *byyearday) : !in(i + 1 - year_len, *byyearday) && !in(i - year_len - next_len, *byyearday);
            if (out) filtered = true; else days.push_back(i);
        }
    }

    void time_set()
    {
        times.clear();
        if (freq == HOURLY) { for (auto m : *byminute) for (auto s : *bysecond) times.push_back(clock(hour, m, s)); std::sort(times.begin(), times.end()); }
        else if (freq == MINUTELY) { for (auto s : *bysecond) times.push_back(clock(hour, minute, s)); std::sort(times.begin(), times.end()); }
        else times.push_back(clock(hour, minute, second));
    }

    int64_t step(int64_t &value, const std::optional<Ints> &by, int base) const     // to the next one the rule names; how often it went round
    {
        if (!by || by->empty()) { int64_t v = value + interval; value = mod_floor(v, base); return div_floor(v, base); }
        int64_t sum = 0;
        for (int i = 0; i < base; i++) { int64_t v = value + interval; sum += div_floor(v, base); value = mod_floor(v, base); if (in(value, *by)) return sum; }
        throw K(K::TYPE, "cannot unpack non-iterable NoneType object");
    }

    bool advance()                                              // false at the end of time
    {
        bool fix = false;
        auto ok = [](int64_t x, const std::optional<Ints> &v) { return !v || v->empty() || in(x, *v); };
        if (freq == YEARLY) { year += interval; if (year > 9999) return false; rebuild(year, month); }
        else if (freq == MONTHLY) {
            month += interval;
            if (month > 12) { year += month / 12; month %= 12; if (!month) { month = 12; year--; } if (year > 9999) return false; }
            rebuild(year, month);
        } else if (freq == WEEKLY) { day += (wkst > weekday ? -(weekday + 1 + (6 - wkst)) : -(weekday - wkst)) + interval * 7; weekday = wkst; fix = true; }
        else if (freq == DAILY) { day += interval; fix = true; }
        else if (freq == HOURLY) {
            if (filtered) hour += div_floor(23 - hour, interval) * interval;    // to the last one before the next day
            int64_t n = step(hour, byhour, 24);
            if (n) { day += n; fix = true; }
            time_set();
        } else if (freq == MINUTELY) {
            if (filtered) minute += div_floor(1439 - (hour * 60 + minute), interval) * interval;
            bool good = false;
            for (int64_t j = 0, n = 1440 / std::gcd(interval, (int64_t)1440); j < n && !good; j++) {
                hour += step(minute, byminute, 60);
                int64_t n_ = div_floor(hour, 24); hour = mod_floor(hour, 24);
                if (n_) { day += n_; fix = true; }
                good = ok(hour, byhour);
            }
            if (!good) throw K(K::VALUE, "Invalid combination of interval and byhour resulting in empty rule.");
            time_set();
        } else {
            if (filtered) second += div_floor(86399 - (hour * 3600 + minute * 60 + second), interval) * interval;
            bool good = false;
            for (int64_t j = 0, n = 86400 / std::gcd(interval, (int64_t)86400); j < n && !good; j++) {
                minute += step(second, bysecond, 60);
                int64_t n_ = div_floor(minute, 60); minute = mod_floor(minute, 60);
                if (n_) { hour += n_; n_ = div_floor(hour, 24); hour = mod_floor(hour, 24); if (n_) { day += n_; fix = true; } }
                good = ok(hour, byhour) && ok(minute, byminute) && ok(second, bysecond);
            }
            if (!good) throw K(K::VALUE, "Invalid combination of interval, byhour and byminute resulting in empty rule.");
            time_set();
        }
        if (fix && day > 28) {
            int most = days_in(year, (int)month);
            if (day > most) {
                while (day > most) { day -= most; if (++month == 13) { month = 1; if (++year > 9999) return false; } most = days_in(year, (int)month); }
                rebuild(year, month);
            }
        }
        return true;
    }

    void give(int64_t t)
    {
        if (over) return;
        if (until && t > *until) over = true;
        else if (t >= start) { if (count && --*count < 0) over = true; else ready.push_back(t); }
    }

    void fill()
    {
        ready.clear(); taken = 0;
        if (!begun) {
            begun = true; rebuild(year, month);
            if (freq >= HOURLY) {
                auto off = [](int64_t x, const std::optional<Ints> &v) { return v && !v->empty() && !in(x, *v); };
                if (off(hour, byhour) || (freq >= MINUTELY && off(minute, byminute)) || (freq >= SECONDLY && off(second, bysecond))) times.clear(); else time_set();
            }
        } else {
            if (!interval && (!count || *count == last_count) && !(freq >= HOURLY && filtered)) throw K(K::VALUE, "the interval is 0");       // dateutil would go round for ever
            if (!advance()) { over = true; return; }
        }
        last_count = count.value_or(0);
        day_set();
        auto moment = [&](int i, int64_t time) { return (int64_t)(Date((int64_t)year_at + i).o - 1) * DAY + time; };
        if (setpos && !setpos->empty() && !times.empty()) {
            Ints found;
            int64_t n = (int64_t)times.size();
            for (auto p : *setpos) {
                if (p > 0) p--;
                int64_t d = div_floor(p, n), size = (int64_t)days.size();
                if (d < 0) d += size;
                if (d >= 0 && d < size) found.push_back(moment(days[d], times[mod_floor(p, n)]));
            }
            sorted(found);
            for (auto t : found) give(t);
        } else for (int i : days) { for (auto t : times) { give(moment(i, t)); if (over) return; } if (over) return; }
    }
    int64_t last_count = -1;

    bool next(int64_t &t) override
    {
        while (taken >= ready.size()) { if (over) return false; fill(); }
        t = ready[taken++];
        return true;
    }
};

static std::unique_ptr<Rule> read_rule(const Str &line, std::optional<int64_t> start, bool aware, bool ignoretz)
{
    Str value = line;
    if (has(line, ":")) {
        auto p = split(line, ":");
        if (p.size() > 2) throw K(K::VALUE, "too many values to unpack (expected 2)");
        if (p[0] != "RRULE") throw K(K::VALUE, "unknown parameter name");
        value = p[1];
    }
    auto r = std::make_unique<Rule>();
    int64_t today = (now_in(computer_zone()).date().o - 1) * DAY;
    for (auto &pair : split(value, ";")) {
        auto p = split(pair, "=");
        if (p.size() < 2) throw K(K::VALUE, "not enough values to unpack (expected 2, got 1)");
        if (p.size() > 2) throw K(K::VALUE, "too many values to unpack (expected 2)");
        Str n = upper(p[0]), v = upper(p[1]);
        auto bad = [&] { throw K(K::VALUE, "invalid '" + n + "': " + v); };
        auto one = [&](const Str &s) { auto x = whole_number(s); if (!x) bad(); return *x; };
        auto day = [&](const Str &s) { for (int i = 0; i < 7; i++) if (s == WEEK[i]) return i; bad(); return 0; };
        std::map<Str, std::optional<Ints> *> lists{ { "BYSETPOS", &r->setpos }, { "BYMONTH", &r->bymonth }, { "BYMONTHDAY", &r->bymonthday }, { "BYYEARDAY", &r->byyearday }, { "BYEASTER", &r->byeaster },
                                                    { "BYWEEKNO", &r->byweekno }, { "BYHOUR", &r->byhour }, { "BYMINUTE", &r->byminute }, { "BYSECOND", &r->bysecond } };
        if (n == "INTERVAL") r->interval = one(v);
        else if (n == "COUNT") r->count = one(v);
        else if (n == "FREQ") { int k = -1; for (int i = 0; i < 7; i++) if (v == FREQ[i]) k = i; if (k < 0) bad(); r->freq = k; }
        else if (n == "WKST") r->wkst = day(v);
        else if (n == "UNTIL") {
            Read t{};
            try { t = read_date_text(v, false, today); } catch (const Fault &e) { if (e.kind == Fault::OVERFLOWS) throw; bad(); }
            r->until = t.us; r->until_aware = t.aware && !ignoretz;
        } else if (auto l = lists.find(n); l != lists.end()) { Ints x; for (auto &s : split(v, ",")) x.push_back(one(s)); *l->second = x; }
        else if (n == "BYDAY" || n == "BYWEEKDAY") {
            Vec<std::pair<int, int64_t>> x;
            for (auto &s : split(v, ",")) {
                Str w, k;
                bool numbered = true;
                if (has(s, "(")) { auto q = split(s, "("); w = q[0]; k = cut(q[1], 0, -1); }        // TH(+1)
                else {                                                                              // +1TH
                    if (s.empty()) bad();
                    size_t i = 0;
                    while (i + 1 < s.size() && strchr("+-0123456789", s[i])) i++;
                    k = s.substr(0, i); w = s.substr(i); numbered = i > 0;
                }
                int64_t nth = numbered ? one(k) : 0;
                int d = day(w);
                if (numbered && !nth) bad();
                x.emplace_back(d, nth);
            }
            r->byday = x;
        } else throw K(K::VALUE, "unknown parameter '" + n + "'");
    }
    if (r->freq < 0) throw K(K::TYPE, "rrule.__init__() missing 1 required positional argument: 'freq'");
    r->prepare(start ? *start : now_in(computer_zone()).us, aware);
    if (aware) throw K(K::TYPE, "can't compare offset-naive and offset-aware datetimes");
    return r;
}

struct Dates : Source {
    Ints v;
    size_t i = 0;
    explicit Dates(Ints d) : v(std::move(d)) { std::sort(v.begin(), v.end()); }
    bool next(int64_t &t) override { if (i >= v.size()) return false; t = v[i++]; return true; }
};

/* Several rules and dates together, without what others take out. */
struct Set : Source {
    struct One { std::unique_ptr<Source> s; int64_t t; };
    Vec<std::unique_ptr<Source>> first[2];
    Vec<One> live[2];
    bool begun = false;
    std::optional<int64_t> last;

    static One *least(Vec<One> &v) { One *m = nullptr; for (auto &x : v) if (!m || x.t < m->t) m = &x; return m; }
    static void on(Vec<One> &v, One *x) { if (!x->s->next(x->t)) v.erase(v.begin() + (x - v.data())); }
    bool next(int64_t &t) override
    {
        if (!begun) { begun = true; for (int k = 0; k < 2; k++) for (auto &s : first[k]) { One o{ std::move(s), 0 }; if (o.s->next(o.t)) live[k].push_back(std::move(o)); } }
        while (auto *r = least(live[0])) {
            bool good = false;
            t = r->t;
            if (!last || *last != t) {
                One *x;
                while ((x = least(live[1])) && x->t < t) on(live[1], x);
                good = !x || x->t != t; last = t;
            }
            on(live[0], r);
            if (good) return true;
        }
        return false;
    }
};

std::unique_ptr<Source> parse(View text, std::optional<int64_t> start, bool compatible, bool ignoretz)
{
    Str s = upper(text);
    if (strip(s).empty()) throw K(K::VALUE, "empty string");
    Strs lines;
    if (compatible) for (auto &l : lines_of(s)) { Str r = rstrip(l); if (r.empty()) continue; if (!lines.empty() && r[0] == ' ') lines.back() += r.substr(1); else lines.push_back(l); }
    else lines = words_of(s);
    if (!compatible && lines.size() == 1 && (!has(s, ":") || g_str_has_prefix(s.c_str(), "RRULE:"))) return read_rule(lines[0], start, false, ignoretz);
    Strs rrules, rdates, exrules;
    Ints exdates;
    bool aware = false, mixed = false;
    int64_t today = (now_in(computer_zone()).date().o - 1) * DAY;
    auto date = [&](const Str &x) { Read t = read_date_text(x, false, today); if (t.aware && !ignoretz) mixed = true; return t.us; };
    for (auto &l : lines) {
        auto p = partition(l, ":");
        Strs parms;
        Str name = "RRULE", value = l;
        if (!p.sep.empty()) { parms = split(p.a, ";"); name = parms[0]; value = p.b; parms.erase(parms.begin()); }
        auto unsupported = [&](const Str &x) { throw K(K::VALUE, "unsupported " + name + " parm: " + x); };
        auto dates = [&] {
            int seen = 0;
            bool zone = false;
            for (auto &x : parms) {
                if (g_str_has_prefix(x.c_str(), "TZID=")) { zone = true; continue; }
                if (x != "VALUE=DATE-TIME" && x != "VALUE=DATE") throw K(K::VALUE, "unsupported parm: " + x);
                if (seen++) throw K(K::VALUE, "Duplicate value parameter found in: " + x);
            }
            Ints v;
            for (auto &x : split(value, ",")) v.push_back(date(x));
            mixed |= zone;
            return v;
        };
        if (name == "RRULE") { for (auto &x : parms) unsupported(x); rrules.push_back(value); }
        else if (name == "RDATE") { for (auto &x : parms) if (x != "VALUE=DATE-TIME") unsupported(x); rdates.push_back(value); }
        else if (name == "EXRULE") { for (auto &x : parms) unsupported(x); exrules.push_back(value); }
        else if (name == "EXDATE") { auto v = dates(); exdates.insert(exdates.end(), v.begin(), v.end()); }
        else if (name == "DTSTART") {
            auto v = dates();
            if (v.size() != 1) throw K(K::VALUE, "Multiple DTSTART values specified:" + value);
            start = v[0]; aware = mixed; mixed = false;
        } else throw K(K::VALUE, "unsupported property: " + name);
    }
    if (!compatible && rrules.size() <= 1 && rdates.empty() && exrules.empty() && exdates.empty()) {
        if (rrules.empty()) throw K(K::INDEX, "list index out of range");
        return read_rule(rrules[0], start, aware, ignoretz);
    }
    auto set = std::make_unique<Set>();
    for (auto &x : rrules) set->first[0].push_back(read_rule(x, start, aware, ignoretz));
    Ints more;
    for (auto &x : rdates) for (auto &y : split(x, ",")) more.push_back(date(y));
    for (auto &x : exrules) set->first[1].push_back(read_rule(x, start, aware, ignoretz));
    if (mixed) throw K(K::TYPE, "can't compare offset-naive and offset-aware datetimes");
    if (compatible && start) more.push_back(*start);
    set->first[0].push_back(std::make_unique<Dates>(more)); set->first[1].push_back(std::make_unique<Dates>(exdates));
    return set;
}

Vec<int64_t> between(Source &s, int64_t a, int64_t b)
{
    Ints out;
    for (int64_t t; s.next(t) && t <= b;) if (t >= a) out.push_back(t);
    return out;
}
}
