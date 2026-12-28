#include "ical.h"

namespace ical {
const char *const PRODID = "-//Cheetah//Calendar//EN";
static const char *const DAYS[] = { "MO", "TU", "WE", "TH", "FR", "SA", "SU" };
static const std::pair<const char *, const char *> WINDOWS[] = {      // names Outlook and Exchange use
    { "UTC", "UTC" }, { "GMT Standard Time", "Europe/London" }, { "Greenwich Standard Time", "Atlantic/Reykjavik" }, { "W. Europe Standard Time", "Europe/Berlin" }, { "Central Europe Standard Time", "Europe/Budapest" },
    { "Romance Standard Time", "Europe/Paris" }, { "Central European Standard Time", "Europe/Warsaw" }, { "E. Europe Standard Time", "Europe/Chisinau" }, { "FLE Standard Time", "Europe/Kiev" }, { "GTB Standard Time", "Europe/Bucharest" },
    { "Russian Standard Time", "Europe/Moscow" }, { "Turkey Standard Time", "Europe/Istanbul" }, { "Israel Standard Time", "Asia/Jerusalem" }, { "South Africa Standard Time", "Africa/Johannesburg" }, { "Arabian Standard Time", "Asia/Dubai" },
    { "India Standard Time", "Asia/Kolkata" }, { "SE Asia Standard Time", "Asia/Bangkok" }, { "China Standard Time", "Asia/Shanghai" }, { "Singapore Standard Time", "Asia/Singapore" }, { "Tokyo Standard Time", "Asia/Tokyo" },
    { "Korea Standard Time", "Asia/Seoul" }, { "AUS Eastern Standard Time", "Australia/Sydney" }, { "E. Australia Standard Time", "Australia/Brisbane" }, { "New Zealand Standard Time", "Pacific/Auckland" },
    { "Hawaiian Standard Time", "Pacific/Honolulu" }, { "Alaskan Standard Time", "America/Anchorage" }, { "Pacific Standard Time", "America/Los_Angeles" }, { "Mountain Standard Time", "America/Denver" },
    { "US Mountain Standard Time", "America/Phoenix" }, { "Central Standard Time", "America/Chicago" }, { "Eastern Standard Time", "America/New_York" }, { "Atlantic Standard Time", "America/Halifax" },
    { "Argentina Standard Time", "America/Buenos_Aires" }, { "E. South America Standard Time", "America/Sao_Paulo" } };

/* ---- the text format ---- */
Str Prop::text() const
{
    Str out;
    for (size_t i = 0; i < value.size(); i++) {
        if (value[i] == '\\' && i + 1 < value.size() && strchr("\\;,nN", value[i + 1]) && value[i + 1]) { char c = value[++i]; out += c == 'n' || c == 'N' ? '\n' : c; }
        else out += value[i];
    }
    return out;
}

Str Prop::line() const
{
    Str out = name;
    for (auto &[k, v] : params) {
        Strs q;
        for (auto &x : v) q.push_back(x.find_first_of(":;,") != Str::npos ? "\"" + swap_all(x, "\"", "'") + "\"" : x);
        out += ";" + k + "=" + join(",", q);
    }
    return out + ":" + value;
}

Vec<Prop> Comp::all(View n) const { Vec<Prop> v; for (auto &p : props) if (p.name == n) v.push_back(p); return v; }
const Prop *Comp::get(View n) const { for (auto &p : props) if (p.name == n) return &p; return nullptr; }
Str Comp::text(View n, View otherwise) const { auto *p = get(n); return p ? p->text() : Str(otherwise); }
Vec<CompP> Comp::sub(View n) const { Vec<CompP> v; for (auto &k : kids) if (k->name == n) v.push_back(k); return v; }
void Comp::drop(std::initializer_list<View> names) { std::erase_if(props, [&](const Prop &p) { for (auto n : names) if (p.name == n) return true; return false; }); }

void Comp::put(const Str &n, const std::optional<Str> &value, Vec<std::pair<Str, Strs>> params)
{
    size_t at = 0;
    while (at < props.size() && props[at].name != n) at++;
    drop({ n });
    if (value) props.insert(props.begin() + std::min(at, props.size()), Prop(n, *value, std::move(params)));
}

void Comp::put_text(const Str &n, const Str &t) { put(n, t.empty() ? std::nullopt : std::optional<Str>(escape(t))); }

CompP Comp::copy() const
{
    CompP c = comp(name, props);
    for (auto &k : kids) c->kids.push_back(k->copy());
    return c;
}

static void write_to(const Comp &c, Str &out)
{
    out += fold_line("BEGIN:" + c.name);
    for (auto &p : c.props) out += fold_line(p.line());
    for (auto &k : c.kids) write_to(*k, out);
    out += fold_line("END:" + c.name);
}
Str Comp::write() const { Str out; write_to(*this, out); return out; }

Str escape(const Str &t) { return swap_all(swap_all(swap_all(swap_all(swap_all(t, "\\", "\\\\"), "\r\n", "\n"), "\n", "\\n"), ";", "\\;"), ",", "\\,"); }

/* At most 75 bytes a line, never cutting a letter in two. */
Str fold_line(const Str &line)
{
    Str out;
    size_t at = 0;
    bool more = false;
    while (line.size() - at > (size_t)(75 - more)) {
        size_t n = 75 - more;
        while (n && (line[at + n] & 0xC0) == 0x80) n--;
        out += line.substr(at, n) + "\r\n "; at += n; more = true;
    }
    return out + line.substr(at) + "\r\n";
}

Vec<CompP> parse(View bytes)
{
    static Re LINE("([A-Za-z0-9-]+)((?:;[^=;:]+=(?:\"[^\"]*\"|[^\";:]*)(?:\"[^\"]*\"|[^\";:]*)*)*):(.*)", "s");
    static Re PARAM(";([^=;:]+)=((?:\"[^\"]*\"|[^\";:])*)"), VALUE("\"[^\"]*\"|[^,]+");
    if (bytes.starts_with("\xef\xbb\xbf")) bytes.remove_prefix(3);
    Str text = swap_all(swap_all(valid(bytes), "\r\n", "\n"), "\r", "\n");
    text = swap_all(swap_all(text, "\n ", ""), "\n\t", "");
    Vec<CompP> stack, out;
    for (auto &l : split(text, "\n")) {
        if (strip(l).empty()) continue;
        Match m = LINE.match(l);
        if (!m) continue;                                   // a broken line is no reason to lose the rest
        Str name = upper(m[1]), value = m[3];
        Vec<std::pair<Str, Strs>> params;
        Str given = m[2];
        for (auto &p : PARAM.all(given)) {
            Str k = upper(p[1]), v = p[2];
            Strs vs;
            for (auto &x : VALUE.all(v)) vs.push_back(strip(x[0], "\""));
            bool found = false;
            for (auto &have : params) if (have.first == k) { have.second = vs; found = true; }
            if (!found) params.emplace_back(k, vs);
        }
        if (name == "BEGIN") stack.push_back(comp(strip(value)));
        else if (name == "END") {
            if (stack.empty()) throw Bad("END without BEGIN");
            CompP c = stack.back(); stack.pop_back();
            if (!stack.empty()) stack.back()->kids.push_back(c); else if (c->name == "VCALENDAR") out.push_back(c);
        } else if (!stack.empty()) stack.back()->props.emplace_back(name, value, params);
    }
    if (!stack.empty() || out.empty()) throw Bad("This is not a complete calendar.");
    return out;
}

/* ---- time ---- */
Str local_name()
{
    static std::optional<Str> name;
    if (name) return *name;
    Str t = lstrip(env("TZ"), ":");
    if (t.empty()) {
        Str p = real_path("/etc/localtime");
        size_t at = p.find("zoneinfo/");
        if (at != Str::npos) t = p.substr(at + 9);
        if (t.empty()) t = strip(read_or("/etc/timezone"));
    }
    name = system_zone(t) ? t : Str();
    return *name;
}

ZoneP local() { Str n = local_name(); ZoneP z = n.empty() ? nullptr : system_zone(n); return z ? z : computer_zone(); }
When now() { return now_in(local()); }

/* A time zone by the name in an event; the calendar's own description serves for unknown names. */
ZoneP zone(const Str &tzid, const Comp *cal)
{
    Str name = strip(tzid, "/"), windows;
    for (auto &[w, z] : WINDOWS) if (name == w) windows = z;
    Strs p = split(name, "/");
    auto last = [&](size_t n) { return join("/", Strs(p.end() - std::min(n, p.size()), p.end())); };
    for (auto &n : { name, windows, last(2), last(3) }) if (!n.empty()) if (ZoneP z = system_zone(n)) return z;
    if (cal) for (auto &z : cal->sub("VTIMEZONE")) {
        if (z->text("TZID") != tzid) continue;
        try { if (ZoneP got = described_zone(z->write(), tzid)) return got; } catch (const Trouble &) {}
    }
    return local();
}

When read_time(const Str &value, const Prop *params, const Comp *cal)
{
    static Re DAY_("^\\d{8}$"), TIME("^(\\d{8})T(\\d{6})(Z?)$");
    Str v = strip(value);
    auto num = [&](const Str &s, size_t a, size_t n) { return (int64_t)g_ascii_strtoll(s.substr(a, n).c_str(), nullptr, 10); };
    try {
        if (DAY_.match(v)) return When(Date(num(v, 0, 4), num(v, 4, 2), num(v, 6, 2)));
        Match m = TIME.match(v);
        if (!m) throw Bad("Not a time: " + cut(v, 0, 40));
        Str d = m[1], t = m[2];
        int64_t h = num(t, 0, 2), mi = num(t, 2, 2), s = num(t, 4, 2);
        if (s == 60) s = 59;
        if (h > 23 || mi > 59 || s > 59) throw Bad("Not a time: " + cut(v, 0, 40));
        Str tzid = params ? params->first("TZID") : Str();
        ZoneP z = !m[3].empty() ? UTC : !tzid.empty() ? zone(tzid, cal) : local();
        return When(Date(num(d, 0, 4), num(d, 4, 2), num(d, 6, 2)), h * HOUR + mi * MINUTE + s * SECOND, z);
    } catch (const Fault &) { throw Bad("Not a time: " + cut(v, 0, 40)); }
}

static bool utc_name(const Str &k) { return k.empty() || k == "UTC" || k == "Etc/UTC"; }

std::pair<Str, Vec<std::pair<Str, Strs>>> write_time(const When &t)
{
    if (t.is_day) return { t.date().text("%Y%m%d"), { { "VALUE", { "DATE" } } } };
    Str key = t.zone ? t.zone->key() : Str();
    if (!utc_name(key)) return { t.text("%Y%m%dT%H%M%S"), { { "TZID", { key } } } };
    return { t.in(UTC).text("%Y%m%dT%H%M%SZ"), {} };
}

int64_t read_span(const Str &v)
{
    static Re SPAN("^([+-]?)P(?:(\\d+)W)?(?:(\\d+)D)?(?:T(?:(\\d+)H)?(?:(\\d+)M)?(?:(\\d+)S)?)?$");
    Str up = upper(strip(v));
    Match m = SPAN.match(up);
    if (!m) return 0;
    auto n = [&](int i) { return std::min<int64_t>(g_ascii_strtoll(m[i].c_str(), nullptr, 10), 1000000); };
    int64_t us = (n(2) * 7 + n(3)) * DAY + n(4) * HOUR + n(5) * MINUTE + n(6) * SECOND;
    return m[1] == "-" ? -us : us;
}

/* A VTIMEZONE for a zone of the system: its rules as they are around that year. */
CompP describe_zone(const Str &name, int year)
{
    year--;                                                 // from before the year's first change
    ZoneP z = system_zone(name);
    CompP c = comp("VTIMEZONE", { Prop("TZID", name) });
    if (!z) return c;
    auto off = [&](int64_t utc) { int64_t wall; int fold; z->from_utc(utc, wall, fold); return wall - utc; };
    auto sign = [](int64_t d) { int64_t m = std::llabs(d / SECOND) / 60; return fmt("%s%02d%02d", d < 0 ? "-" : "+", m / 60, m % 60); };
    int64_t t = When(Date(year, 1, 1), 0).us, end = When(Date(year + 1, 1, 1), 0).us;
    struct Turn { int64_t at, a, b; };
    Vec<Turn> turns;
    for (; t < end; t += DAY) {
        if (off(t) == off(t + DAY)) continue;
        int64_t a = t, b = t + DAY;
        while (b - a > MINUTE) { int64_t m = a + (b - a) / 2; if (off(m) == off(t)) a = m; else b = m; }
        turns.push_back({ b - mod_floor(b, MINUTE), off(t), off(t + DAY) });
    }
    if (turns.size() != 2) {                                // no summer time
        Str o = sign(off(When(Date(year, 1, 1), 0).us));
        c->kids.push_back(comp("STANDARD", { Prop("DTSTART", "19700101T000000"), Prop("TZOFFSETFROM", o), Prop("TZOFFSETTO", o) }));
        return c;
    }
    for (auto &x : turns) {
        When w = When::naive(x.at + x.a);                   // on the wall clock before it changes
        Date d = w.date();
        bool last = (d + 7).month() != d.month();
        c->kids.push_back(comp(x.b > x.a ? "DAYLIGHT" : "STANDARD", { Prop("DTSTART", w.text("%Y%m%dT%H%M%S")), Prop("TZOFFSETFROM", sign(x.a)), Prop("TZOFFSETTO", sign(x.b)),
            Prop("RRULE", fmt("FREQ=YEARLY;BYMONTH=%d;BYDAY=%d%s", d.month(), last ? -1 : (d.day() - 1) / 7 + 1, DAYS[d.weekday()])) }));
    }
    return c;
}

/* ---- events ---- */
Str Occ::title() const { Str t = strip(comp->text("SUMMARY")); return t.empty() ? "Untitled" : t; }
std::pair<Str, Str> Occ::key() const { return { res->uid, rid.str() }; }

Date Occ::last() const
{
    if (all_day()) return std::max(start.date(), end.date() - 1);
    When e = end.in(local());
    return e.time() == 0 && end > start ? e.date() - 1 : e.date();
}

bool before(const OccP &a, const OccP &b)
{
    if (a->all_day() != b->all_day()) return a->all_day();  // whole days first
    When x = instant(a->start), y = instant(b->start);
    if (!(x == y)) return x < y;
    return fold(a->title()) < fold(b->title());
}

Resource::Resource(CompP c) : cal(std::move(c)) { auto v = cal->sub("VEVENT"); if (!v.empty()) uid = v[0]->text("UID"); }

Vec<ResP> Resource::split(const CompP &cal)
{
    Vec<std::pair<Str, Vec<CompP>>> by;
    for (auto &e : cal->sub("VEVENT")) {
        if (!e->get("DTSTART")) continue;
        if (!e->get("UID")) e->put("UID", new_uid());
        Str u = e->text("UID");
        auto i = std::find_if(by.begin(), by.end(), [&](auto &x) { return x.first == u; });
        if (i == by.end()) by.push_back({ u, { e } }); else i->second.push_back(e);
    }
    Vec<std::pair<Str, CompP>> zones;
    for (auto &z : cal->sub("VTIMEZONE")) {
        Str n = z->text("TZID");
        auto i = std::find_if(zones.begin(), zones.end(), [&](auto &x) { return x.first == n; });
        if (i == zones.end()) zones.push_back({ n, z }); else i->second = z;
    }
    Vec<ResP> out;
    for (auto &[u, es] : by) {
        std::set<Str> used;
        for (auto &e : es) for (auto &p : e->props) if (auto *v = p.param("TZID")) used.insert(v->begin(), v->end());
        CompP c = comp("VCALENDAR", { Prop("VERSION", "2.0"), Prop("PRODID", PRODID) });
        for (auto &[n, z] : zones) if (used.count(n)) c->kids.push_back(z);
        for (auto &e : es) c->kids.push_back(e);
        out.push_back(std::make_shared<Resource>(c));
    }
    return out;
}

CompP Resource::master() const { for (auto &e : cal->sub("VEVENT")) if (!e->get("RECURRENCE-ID")) return e; return nullptr; }
bool Resource::repeats() const { CompP m = master(); return m && (m->get("RRULE") || m->get("RDATE")); }

std::optional<When> Resource::time(const Comp &c, View name) const
{
    auto *p = c.get(name);
    if (!p) return std::nullopt;
    return read_time(p->value, p, cal.get());
}

std::pair<When, When> Resource::span(const Comp &c) const
{
    auto s0 = time(c, "DTSTART");
    if (!s0) throw Bad("An event without a time.");
    When s = *s0;
    auto e0 = time(c, "DTEND");
    When e = e0 ? *e0 : c.get("DURATION") ? s + read_span(c.get("DURATION")->value) : s.is_day ? s + DAY : s;
    if (s.is_day != e.is_day) e = s.is_day ? s + DAY : s;
    return { s, s.is_day ? std::max(e, s + DAY) : std::max(e, s) };
}

int64_t Resource::naive(const When &t, const ZoneP &z) const
{
    if (t.is_day) return t.us;
    return z ? t.in(z).us : t.us;
}

std::set<int64_t> Resource::times(const Comp &c, View name, const ZoneP &z) const
{
    std::set<int64_t> out;
    for (auto &p : c.all(name)) for (auto &v : ::split(p.value, ",")) if (!has(v, "/")) out.insert(naive(read_time(v, &p, cal.get()), z));
    return out;
}

static bool meets(const When &s0, const When &e0, const When &lo, const When &hi)
{
    When s = instant(s0), e = instant(e0);
    return s < hi && (e > lo || (s == e && s >= lo));
}

Vec<OccP> Resource::occurrences(const When &lo, const When &hi)
{
    Vec<OccP> out;
    CompP m = master();
    std::set<int64_t> moved;
    When s, e;
    ZoneP z;
    if (m) { std::tie(s, e) = span(*m); z = s.is_day ? nullptr : s.zone; }
    auto add = [&](const CompP &c, const When &a, const When &b, const When &rid) {
        auto o = std::make_shared<Occ>();
        o->res = shared_from_this(); o->comp = c; o->start = a; o->end = b; o->rid = rid;
        out.push_back(o);
    };
    for (auto &c : cal->sub("VEVENT")) {
        if (c == m) continue;
        auto rid = time(*c, "RECURRENCE-ID");
        if (!rid) continue;
        moved.insert(naive(*rid, z));
        auto [a, b] = span(*c);
        if (meets(a, b, lo, hi) && upper(c->text("STATUS")) != "CANCELLED") add(c, a, b, *rid);
    }
    if (!m || upper(m->text("STATUS")) == "CANCELLED") return out;
    if (!repeats()) {
        if (meets(s, e, lo, hi)) add(m, s, e, s);
        return out;
    }
    int64_t length = naive(e, z) - naive(s, z);
    std::set<int64_t> gone = times(*m, "EXDATE", z);
    gone.insert(moved.begin(), moved.end());
    ZoneP zz = z ? z : local();
    int64_t a = naive(lo, zz) - length - DAY, b = naive(hi, zz) + DAY;
    std::set<int64_t> all;
    for (int64_t t : rule_times(*m, naive(s, z), z, a, b)) all.insert(t);
    for (int64_t t : times(*m, "RDATE", z)) if (a <= t && t <= b) all.insert(t);
    for (int64_t n : all) {
        if (gone.count(n)) continue;
        When x, y;
        if (!z) { x = When(When::naive(n).date()); y = When(When::naive(n + length).date()); }
        else { x = When::naive(n).with_zone(z); y = When::naive(n + length).with_zone(z); }
        if (meets(x, y, lo, hi)) add(m, x, y, x);
    }
    return out;
}

Vec<int64_t> Resource::rule_times(const Comp &m, int64_t start, const ZoneP &z, int64_t a, int64_t b) const
{
    static Re UNTIL("UNTIL=([0-9TZ]+)", "i");
    Vec<int64_t> got;
    if (a <= start && start <= b) got.push_back(start);     // the first one counts, whatever the rule says
    for (auto &p : m.all("RRULE")) {
        Str v = p.value;
        try {
            Match u = UNTIL.search(v);
            if (u) {
                Str said = upper(u[1]), whole = u[0];
                When t = read_time(said);
                When n = t.is_day ? When(t.date(), 23 * HOUR + 59 * MINUTE + 59 * SECOND) : When::naive(z && said.ends_with("Z") ? naive(t, z) : t.us);
                v = swap_all(v, whole, "UNTIL=" + n.text("%Y%m%dT%H%M%S"));
            }
            auto source = rules::parse(v, start);
            auto found = rules::between(*source, a, b);
            if (found.size() > 5000) found.resize(5000);
            got.insert(got.end(), found.begin(), found.end());
        } catch (const Trouble &x) { g_print("calendar: a rule for repeating was not understood: %s %s\n", p.value.c_str(), x.what()); }
    }
    return got;
}

CompP Resource::override_(const Occ &o)
{
    if (o.comp != master()) return o.comp;
    CompP c = o.comp->copy();
    c->drop({ "RRULE", "RDATE", "EXDATE" });
    auto [v, p] = write_time(o.rid);
    c->put("RECURRENCE-ID", v, p); set_span(*c, o.start, o.end);
    cal->kids.push_back(c);
    return c;
}

void Resource::exclude(const Occ &o)
{
    CompP m = master();
    if (o.comp != m) std::erase(cal->kids, o.comp);
    if (m) { auto [v, p] = write_time(o.rid); m->props.emplace_back("EXDATE", v, p); touch(*m); }
}

void Resource::end_before(const Occ &o)
{
    CompP m = master();
    When d = o.rid;
    Str last = d.is_day ? (d - DAY).date().text("%Y%m%d") : (d.in(UTC) - SECOND).text("%Y%m%dT%H%M%SZ");
    Strs keep;
    for (auto &x : ::split(m->get("RRULE") ? m->get("RRULE")->value : Str(), ";")) if (!upper(x).starts_with("UNTIL=") && !upper(x).starts_with("COUNT=")) keep.push_back(x);
    keep.push_back("UNTIL=" + last);
    m->put("RRULE", join(";", keep));
    When from = instant(d);
    std::erase_if(cal->kids, [&](const CompP &k) { return k->name == "VEVENT" && k->get("RECURRENCE-ID") && !(instant(*time(*k, "RECURRENCE-ID")) < from); });
    touch(*m);
}

void Resource::set_span(Comp &c, const When &start, const When &end)
{
    c.drop({ "DURATION" });
    auto [a, p] = write_time(start);
    c.put("DTSTART", a, p);
    auto [b, q] = write_time(end);
    c.put("DTEND", b, q);
    for (const When *t : { &start, &end }) {
        Str key = !t->is_day && t->zone ? t->zone->key() : Str();
        if (utc_name(key)) continue;
        bool there = false;
        for (auto &z : cal->sub("VTIMEZONE")) there |= z->text("TZID") == key;
        if (!there) cal->kids.insert(cal->kids.begin(), describe_zone(key, t->date().year()));
    }
}

/* Give every appearance the new time of this one, exceptions included. */
void Resource::move_all(const Occ &o, const When &start, const When &end)
{
    CompP m = master();
    When s = span(*m).first;
    ZoneP z = s.is_day ? nullptr : s.zone;
    if (s.is_day != start.is_day) {                         // from whole days to hours or back: exceptions lose their meaning
        int shift = start.date() - o.first();
        Date first = (s.is_day ? s.date() : s.in(local()).date()) + shift;
        When fresh = start.is_day ? When(first) : When(first, start.time(), start.zone);
        set_span(*m, fresh, fresh + (end - start)); m->drop({ "EXDATE", "RDATE" });
        std::erase_if(cal->kids, [&](const CompP &k) { return k->name == "VEVENT" && k != m; });
        return;
    }
    int64_t shift = naive(start, z) - naive(o.start, z);
    auto back = [&](int64_t n) { return z ? When::naive(n).with_zone(z) : When(When::naive(n).date()); };
    When fresh = back(naive(s, z) + shift);
    set_span(*m, fresh, back(naive(fresh, z) + (naive(end, z) - naive(start, z))));
    if (!shift) return;
    for (auto *name : { "EXDATE", "RDATE" }) {
        auto old = times(*m, name, z);
        m->drop({ name });
        for (int64_t t : old) { auto [v, p] = write_time(back(t + shift)); m->props.emplace_back(name, v, p); }
    }
    for (auto &k : cal->sub("VEVENT")) if (k != m) {
        auto rid = time(*k, "RECURRENCE-ID");
        if (!rid) continue;
        auto [v, p] = write_time(back(naive(*rid, z) + shift));
        k->put("RECURRENCE-ID", v, p);
    }
}

void Resource::touch(Comp &c)
{
    Str t = now_in(UTC).text("%Y%m%dT%H%M%SZ");
    c.put("DTSTAMP", t); c.put("LAST-MODIFIED", t);
    auto n = to_int(c.text("SEQUENCE", "0"));
    c.put("SEQUENCE", std::to_string(n.value_or(0) + 1));
}

Str new_uid() { return upper(take(g_uuid_string_random())); }

ResP new_event(const Str &title, const When &start, const When &end)
{
    auto r = std::make_shared<Resource>(comp("VCALENDAR", { Prop("VERSION", "2.0"), Prop("PRODID", PRODID) }, { comp("VEVENT", { Prop("UID", new_uid()) }) }));
    CompP e = r->master();
    r->uid = e->text("UID");
    e->put("CREATED", now_in(UTC).text("%Y%m%dT%H%M%SZ")); Resource::touch(*e); e->put("SEQUENCE", "0"); e->put_text("SUMMARY", title); r->set_span(*e, start, end);
    return r;
}

Vec<int64_t> alarms(const Comp &c)
{
    Vec<int64_t> out;
    for (auto &a : c.sub("VALARM")) {
        auto *t = a->get("TRIGGER");
        if (t && upper(t->param("RELATED") ? t->first("RELATED") : "START") == "START" && has(upper(t->value), "P")) out.push_back(-read_span(t->value) / SECOND);
    }
    return out;
}

void set_alarm(Comp &c, std::optional<int64_t> seconds)
{
    std::erase_if(c.kids, [](const CompP &k) { return k->name == "VALARM"; });
    if (!seconds) return;
    int64_t a = std::llabs(*seconds), d = a / 86400, h = a % 86400 / 3600, s = a % 3600;
    Str v = "P" + (d ? fmt("%dD", d) : Str());
    if (h || s || !d) v += "T" + (h ? fmt("%dH", h) : Str()) + (s || !h ? fmt("%dM", s / 60) : Str());
    auto *sum = c.get("SUMMARY");
    c.kids.push_back(comp("VALARM", { Prop("ACTION", "DISPLAY"), Prop("DESCRIPTION", sum ? sum->value : Str("Reminder")), Prop("TRIGGER", (*seconds > 0 ? "-" : "") + v) }));
}

Vec<When> reminder_times(const Occ &o)
{
    Vec<When> out;
    When base = instant(o.start), end = instant(o.end);
    for (auto &a : o.comp->sub("VALARM")) {
        auto *t = a->get("TRIGGER");
        if (!t) continue;
        if (has(upper(t->value), "P")) out.push_back((upper(t->first("RELATED")) == "END" ? end : base) + read_span(t->value));
        else if (!o.res->repeats()) { try { out.push_back(instant(read_time(t->value, t))); } catch (const Bad &) {} }
    }
    return out;
}
}
