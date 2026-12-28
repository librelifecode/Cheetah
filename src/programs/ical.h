/* iCalendar (RFC 5545): reading, writing, repeating events and time zones.  As cheetah/ical.py, which the menu bar
 * still uses: the two write the same files.  What Cheetah has no use for is kept as it was. */
#pragma once
#include "dates.h"

namespace ical {
struct Bad : Trouble { using Trouble::Trouble; };

struct Prop {
    Str name, value;
    Vec<std::pair<Str, Strs>> params;
    Prop(const Str &n, const Str &v, Vec<std::pair<Str, Strs>> p = {}) : name(upper(n)), value(v), params(std::move(p)) {}
    const Strs *param(View k) const { for (auto &x : params) if (x.first == k) return &x.second; return nullptr; }
    Str first(View k) const { auto *v = param(k); return v && !v->empty() ? (*v)[0] : Str(); }
    Str text() const;
    Str line() const;
};

struct Comp;
using CompP = std::shared_ptr<Comp>;
struct Comp {                                               // VCALENDAR, VEVENT, VALARM…
    Str name;
    Vec<Prop> props;
    Vec<CompP> kids;
    explicit Comp(const Str &n, Vec<Prop> p = {}, Vec<CompP> k = {}) : name(upper(n)), props(std::move(p)), kids(std::move(k)) {}
    Vec<Prop> all(View n) const;
    const Prop *get(View n) const;
    Str text(View n, View otherwise = "") const;
    Vec<CompP> sub(View n) const;
    void drop(std::initializer_list<View> names);
    void put(const Str &n, const std::optional<Str> &value, Vec<std::pair<Str, Strs>> params = {});     // replaces where it stands, or adds; nothing removes
    void put_text(const Str &n, const Str &text);
    CompP copy() const;                                     // all of it, anew
    Str write() const;
};
inline CompP comp(const Str &n, Vec<Prop> p = {}, Vec<CompP> k = {}) { return std::make_shared<Comp>(n, std::move(p), std::move(k)); }

Str escape(const Str &t);
Str fold_line(const Str &line);
Vec<CompP> parse(View bytes);                               // the calendars in a text; throws Bad

Str local_name();                                           // the computer's time zone by its proper name, or ""
ZoneP local();
When now();
ZoneP zone(const Str &tzid, const Comp *cal);
When read_time(const Str &value, const Prop *params = nullptr, const Comp *cal = nullptr);      // throws Bad
std::pair<Str, Vec<std::pair<Str, Strs>>> write_time(const When &t);
int64_t read_span(const Str &v);                            // microseconds
CompP describe_zone(const Str &name, int year);
inline When start_of(Date d, ZoneP z = nullptr) { return When(d, 0, z ? z : local()); }
inline When instant(const When &t) { return t.is_day ? start_of(t.date()) : t; }

struct Resource;
using ResP = std::shared_ptr<Resource>;

/* One appearance of an event.  For whole days start and end are dates, the end being the day after. */
struct Occ {
    ResP res;
    CompP comp;
    When start, end, rid;
    const void *calendar = nullptr;                         // the calstore::Calendar it is from
    std::shared_ptr<void> held;                             // which stays as long as this does
    bool all_day() const { return start.is_day; }
    Str title() const;
    std::pair<Str, Str> key() const;
    Date first() const { return all_day() ? start.date() : start.in(local()).date(); }
    Date last() const;                                      // the last day it touches
};
using OccP = std::shared_ptr<Occ>;
bool before(const OccP &a, const OccP &b);                  // Occ.sort

/* What a server keeps at one address: an event, with the changed copies of a repeating one. */
struct Resource : std::enable_shared_from_this<Resource> {
    CompP cal;
    Str uid;
    explicit Resource(CompP c);
    static Vec<ResP> split(const CompP &cal);               // one for each event of a calendar file
    CompP master() const;
    bool repeats() const;
    std::optional<When> time(const Comp &c, View name) const;
    std::pair<When, When> span(const Comp &c) const;
    Vec<OccP> occurrences(const When &lo, const When &hi);  // everything between two moments, in no order
    ResP copy() const { return std::make_shared<Resource>(cal->copy()); }
    Str write() const { return cal->write(); }
    /* changes */
    CompP override_(const Occ &o);                          // the component to change when only this appearance is to
    void exclude(const Occ &o);
    void end_before(const Occ &o);
    void set_span(Comp &c, const When &start, const When &end);
    void move_all(const Occ &o, const When &start, const When &end);
    static void touch(Comp &c);
private:
    int64_t naive(const When &t, const ZoneP &z) const;     // on the wall clock of the event's zone, the way rules count
    std::set<int64_t> times(const Comp &c, View name, const ZoneP &z) const;
    Vec<int64_t> rule_times(const Comp &m, int64_t start, const ZoneP &z, int64_t a, int64_t b) const;
};

extern const char *const PRODID;
Str new_uid();
ResP new_event(const Str &title, const When &start, const When &end);
Vec<int64_t> alarms(const Comp &c);                         // seconds before the start, for each reminder counted from it
void set_alarm(Comp &c, std::optional<int64_t> seconds);
Vec<When> reminder_times(const Occ &o);
}
