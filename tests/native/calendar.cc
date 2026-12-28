/* Calendar data: the text format, repeating events, time zones, and talking to a server.  As tests/test_calendar.py. */
#include "check.h"
#include "../../src/programs/calstore.h"
#include <csignal>
#include <cstdlib>
#include <sys/prctl.h>

static const bool IN_BERLIN = setenv("TZ", "Europe/Berlin", 1) == 0;     // whole days are counted by the computer's clock
static ZoneP berlin() { return system_zone("Europe/Berlin"); }
static When at(int y, int m, int d, int h = 0, int min = 0) { return When(Date(y, m, d), h * HOUR + min * MINUTE, berlin()); }
static Str crlf(const Str &s) { return swap_all(s, "\n", "\r\n"); }
static ical::ResP res(const Str &body, const Str &extra = "")
{
    return std::make_shared<ical::Resource>(ical::parse("BEGIN:VCALENDAR\r\nVERSION:2.0\r\n" + extra + "BEGIN:VEVENT\r\nUID:x\r\n" + crlf(body) + "\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n")[0]);
}
static Vec<ical::OccP> all(const ical::ResP &r, const When &lo, const When &hi)
{
    auto v = r->occurrences(lo, hi);
    std::sort(v.begin(), v.end(), ical::before);
    return v;
}
static Str days(const ical::ResP &r, const When &lo, const When &hi) { Strs out; for (auto &o : all(r, lo, hi)) out.push_back(std::to_string(o->start.date().day())); return join(" ", out); }
static const When LO = at(2026, 1, 1), HI = at(2026, 6, 1);
static const char *const WEEKLY = "DTSTART;TZID=Europe/Berlin:20260105T090000\nDTEND;TZID=Europe/Berlin:20260105T093000\nRRULE:FREQ=WEEKLY;UNTIL=20260202T080000Z\nEXDATE;TZID=Europe/Berlin:20260112T090000";

TEST(text_survives)
{
    Str t = "Tea; cake, and\nä long \\ line — ";
    for (int i = 0; i < 200; i++) t += "ü";
    Str w = ical::new_event(t, at(2026, 1, 2, 10), at(2026, 1, 2, 11))->write();
    for (auto &l : split(w, "\r\n")) CHECK(l.size() <= 75);
    SAME(ical::Resource(ical::parse(w)[0]).master()->text("SUMMARY"), t);
}

TEST(unknown_fields_are_kept)
{
    Str w = res("DTSTART:20260102T090000Z\nATTENDEE;CN=\"Doe, Jane\";PARTSTAT=ACCEPTED:mailto:j@example.org\nX-FOO;A=1:bar:baz")->write();
    CHECK(has(swap_all(w, "\r\n ", ""), "ATTENDEE;CN=\"Doe, Jane\";PARTSTAT=ACCEPTED:mailto:j@example.org"));
    CHECK(has(w, "X-FOO;A=1:bar:baz"));
}

TEST(not_a_calendar) { for (const char *t : { "", "hello", "BEGIN:VCALENDAR\nBEGIN:VEVENT\nEND:VEVENT" }) THROWS(ical::parse(t)); }

TEST(split_into_events)
{
    auto c = ical::parse("BEGIN:VCALENDAR\nBEGIN:VEVENT\nUID:a\nDTSTART:20260101\nEND:VEVENT\nBEGIN:VEVENT\nUID:b\nDTSTART:20260102\nEND:VEVENT\nBEGIN:VEVENT\nUID:a\nRECURRENCE-ID:20260101\nDTSTART:20260103\nEND:VEVENT\nEND:VCALENDAR")[0];
    Strs got;
    for (auto &r : ical::Resource::split(c)) got.push_back(r->uid + std::to_string(r->cal->sub("VEVENT").size()));
    std::sort(got.begin(), got.end());
    SAME(got, Strs{ "a2", "b1" });
}

TEST(summer_time)
{
    auto got = all(res("DTSTART;TZID=Europe/Berlin:20260327T090000\nDTEND;TZID=Europe/Berlin:20260327T100000\nRRULE:FREQ=DAILY;COUNT=4"), at(2026, 3, 1), at(2026, 5, 1));
    Strs local, utc;
    for (auto &o : got) { local.push_back(o->start.text("%H")); utc.push_back(o->start.in(UTC).text("%H")); }
    SAME(local, Strs{ "09", "09", "09", "09" });
    SAME(utc, Strs{ "08", "08", "07", "07" });
}

TEST(other_names_for_zones)
{
    SAME(ical::zone("W. Europe Standard Time", nullptr)->key(), "Europe/Berlin");
    SAME(ical::zone("/freeassociation.sourceforge.net/Europe/Paris", nullptr)->key(), "Europe/Paris");
    Str z = "BEGIN:VTIMEZONE\r\nTZID:Odd\r\nBEGIN:STANDARD\r\nDTSTART:19700101T000000\r\nTZOFFSETFROM:+0530\r\nTZOFFSETTO:+0530\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n";
    auto got = all(res("DTSTART;TZID=Odd:20260102T120000", z), at(2026, 1, 1), at(2026, 1, 9));
    SAME(got[0]->start.in(UTC).text("%H%M"), "0630");
}

TEST(whole_days)
{
    auto r = res("DTSTART;VALUE=DATE:20260105\nDTEND;VALUE=DATE:20260107");
    auto got = all(r, at(2026, 1, 6), at(2026, 1, 7));
    SAME(got.size(), (size_t)1);
    CHECK(got[0]->all_day() && got[0]->first() == Date(2026, 1, 5) && got[0]->last() == Date(2026, 1, 6));
    CHECK(all(r, at(2026, 1, 7), at(2026, 1, 8)).empty());
}

TEST(until_midnight_is_one_day)
{
    auto got = all(res("DTSTART;TZID=Europe/Berlin:20260105T200000\nDTEND;TZID=Europe/Berlin:20260106T000000"), at(2026, 1, 1), at(2026, 2, 1));
    CHECK(got[0]->last() == Date(2026, 1, 5));
}

TEST(until_and_exceptions) { SAME(days(res(WEEKLY), LO, HI), "5 19 26 2"); }

TEST(monthly)
{
    Strs got;
    for (auto &o : all(res("DTSTART;VALUE=DATE:20260130\nRRULE:FREQ=MONTHLY;BYDAY=-1FR"), LO, at(2026, 4, 1))) got.push_back(o->start.date().iso());
    SAME(got, Strs{ "2026-01-30", "2026-02-27", "2026-03-27" });
}

TEST(moved_one)
{
    auto r = res(WEEKLY);
    auto o = all(r, LO, HI)[1];
    auto c = r->override_(*o);
    r->set_span(*c, at(2026, 1, 20, 14), at(2026, 1, 20, 15));
    r = std::make_shared<ical::Resource>(ical::parse(r->write())[0]);
    SAME(days(r, LO, HI), "5 20 26 2");
    for (auto &x : all(r, LO, HI)) if (x->start.hour() == 14) { r->exclude(*x); break; }
    SAME(days(r, LO, HI), "5 26 2");
}

TEST(move_all)
{
    auto r = res(swap_all(WEEKLY, ";UNTIL=20260202T080000Z", ";COUNT=5"));
    auto o = all(r, LO, HI)[1];
    r->move_all(*o, o->start + 2 * HOUR, o->end + 3 * HOUR);
    Strs got;
    for (auto &x : all(r, LO, HI)) got.push_back(fmt("%d %d %d", x->start.date().day(), x->start.hour(), x->end.hour()));
    SAME(got, Strs{ "5 11 12", "19 11 12", "26 11 12", "2 11 12" });
}

TEST(stop_repeating)
{
    auto r = res(WEEKLY);
    r->end_before(*all(r, LO, HI)[2]);
    SAME(days(r, LO, HI), "5 19");
}

TEST(to_whole_days)
{
    auto r = res("DTSTART;TZID=Europe/Berlin:20260105T090000\nDTEND;TZID=Europe/Berlin:20260105T093000\nRRULE:FREQ=WEEKLY;COUNT=2");
    r->move_all(*all(r, LO, HI)[0], When(Date(2026, 1, 6)), When(Date(2026, 1, 7)));
    Strs got;
    for (auto &o : all(r, LO, HI)) got.push_back(o->start.str());
    SAME(got, Strs{ "2026-01-06", "2026-01-13" });
}

TEST(a_bad_rule_shows_the_first) { SAME(all(res("DTSTART:20260105T090000Z\nRRULE:FREQ=SOMETIMES"), LO, HI).size(), (size_t)1); }

TEST(alarms_round_trip)
{
    for (int64_t s : { 0, 300, 5400, 86400, 90000, 172800 }) {
        auto r = ical::new_event("x", at(2026, 1, 2, 10), at(2026, 1, 2, 11));
        ical::set_alarm(*r->master(), s);
        r = std::make_shared<ical::Resource>(ical::parse(r->write())[0]);
        SAME(ical::alarms(*r->master()), Vec<int64_t>{ s });
        auto when = ical::reminder_times(*all(r, at(2026, 1, 1), at(2026, 2, 1))[0]);
        CHECK(when.size() == 1 && when[0] == at(2026, 1, 2, 10) - s * SECOND);
    }
}

/* ---- the server of tests/davserver.py, told what to do over its input ---- */
struct Server {
    GSubprocess *p = nullptr;
    GOutputStream *in = nullptr;
    GDataInputStream *out = nullptr;
    Str url;
    explicit Server(const Str &auth = "basic")
    {
        Str here = path_join(dir_name(__FILE__), "..");
        Str code = "import sys\nsys.path.insert(0, sys.argv[1])\nimport davserver\nh, s, url = davserver.serve(auth=sys.argv[2]); print(url, flush=True)\n"
                   "for line in sys.stdin:\n    try: exec(line)\n    except Exception as e: print(e, file=sys.stderr)\n    print('', flush=True)\n";
        GSubprocessLauncher *l = g_subprocess_launcher_new((GSubprocessFlags)(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE));
        g_subprocess_launcher_set_child_setup(l, [](gpointer) { prctl(PR_SET_PDEATHSIG, SIGKILL); }, nullptr, nullptr);
        const char *argv[] = { "python3", "-B", "-c", code.c_str(), here.c_str(), auth.c_str(), nullptr };
        p = g_subprocess_launcher_spawnv(l, argv, nullptr);
        g_object_unref(l);
        if (!p) SKIP("no python3");
        in = g_subprocess_get_stdin_pipe(p); out = g_data_input_stream_new(g_subprocess_get_stdout_pipe(p));
        url = line();
    }
    Str line() { char *s = g_data_input_stream_read_line(out, nullptr, nullptr, nullptr); return s ? take(s) : Str(); }
    void run(const Str &python) { Str s = python + "\n"; g_output_stream_write_all(in, s.data(), s.size(), nullptr, nullptr, nullptr); g_output_stream_flush(in, nullptr, nullptr); line(); }
    ~Server() { if (p) { g_subprocess_force_exit(p); g_subprocess_wait(p, nullptr, nullptr); g_object_unref(out); g_object_unref(p); } }
};

TEST(calendars_and_events_on_a_server)
{
    for (const char *auth : { "basic", "digest" }) {
        Server s(auth);
        caldav::Client c(s.url, "cat", "paws");
        auto found = c.calendars();
        SAME(found.size(), (size_t)2);
        caldav::Client wrong(s.url, "cat", "dog");
        bool denied = false;
        try { wrong.calendars(); } catch (const caldav::Failure &e) { denied = e.kind == caldav::Failure::DENIED; }
        CHECK(denied);
        Str cal;
        for (auto &f : found) if (f.name == "Work & Play") cal = f.url;
        Str url = cal + "one.ics", text = ical::new_event("One", at(2026, 1, 2, 10), at(2026, 1, 2, 11))->write();
        Str etag = c.put(url, text, std::nullopt);
        SAME(c.tags(cal).size(), (size_t)1);
        auto got = c.fetch(cal, { url });
        SAME(got.size(), (size_t)1);
        if (!got.empty()) SAME(ical::parse(got[0].text)[0]->sub("VEVENT")[0]->text("SUMMARY"), "One");
        THROWS(c.put(url, text, std::nullopt));
        if (etag.empty()) etag = c.tags(cal)[0].second;
        c.del(url, etag);
        CHECK(c.tags(cal).empty());
    }
}

struct Computer {
    calstore::Store st;
    Computer(const Server &s, const Str &where) : st(path_join(TMP, where))
    {
        auto a = std::make_shared<Json>(Json::object({ { "id", "acc" }, { "name", "Cats" }, { "url", s.url }, { "user", "cat" } }));
        st.accounts.push_back(a); calstore::remember_password("acc", "paws");
        CHECK(st.sync_now().empty());
    }
    calstore::CalP cal(const Str &name = "Work & Play") { for (auto &c : st.calendars) if (c->name == name) return c; throw Trouble("no calendar " + name); }
    Str titles() { st.changed(); Strs v; for (auto &o : st.occurrences(at(2026, 1, 1), at(2026, 2, 1))) v.push_back(o->title()); std::sort(v.begin(), v.end()); return join(", ", v); }
    ical::ResP first() { return cal()->res.at(0).second; }
    void add(const Str &title = "Tea") { st.put(cal(), ical::new_event(title, at(2026, 1, 2, 10), at(2026, 1, 2, 11))); }
    void rename(const Str &old, const Str &title)
    {
        auto c = cal();
        for (auto &[n, x] : c->res) if (x->master()->text("SUMMARY") == old) { auto r = x->copy(); r->master()->put_text("SUMMARY", title); ical::Resource::touch(*r->master()); st.put(c, r); return; }
        CHECK(false);
    }
    Str said() { auto p = st.sync_now(); return p.empty() ? Str() : p[0].text; }
};
static int homes = 0;
#define TWO Server s; Str n = std::to_string(homes++); Computer a(s, n + "a"), b(s, n + "b")
static void both(Computer &a, Computer &b) { SAME(a.said(), ""); SAME(b.said(), ""); }

TEST(there_and_back)
{
    TWO; a.add(); both(a, b); SAME(b.titles(), "Tea");
    b.rename("Tea", "Coffee"); both(b, a); SAME(a.titles(), "Coffee");
    a.st.del(a.cal(), a.first()); both(a, b); SAME(b.titles(), "");
}
TEST(both_changed)
{
    TWO; a.add(); both(a, b);
    a.rename("Tea", "Green tea"); b.rename("Tea", "Black tea"); a.said();
    CHECK(has(b.said(), "Both versions")); a.said(); b.said();
    SAME(a.titles(), "Black tea (my version), Green tea"); SAME(b.titles(), "Black tea (my version), Green tea");
}
TEST(deleted_there_changed_here) { TWO; a.add(); both(a, b); a.st.del(a.cal(), a.first()); b.rename("Tea", "Milk"); both(a, b); a.said(); SAME(a.titles(), "Milk"); }
TEST(changed_there_deleted_here)
{
    TWO; a.add(); both(a, b); b.rename("Tea", "Milk"); b.said();
    a.st.del(a.cal(), a.first()); CHECK(has(a.said(), "kept")); a.said(); SAME(a.titles(), "Milk");
}
TEST(undone_deletion)
{
    TWO; a.add(); both(a, b);
    auto r = a.first(); a.st.del(a.cal(), r); a.st.put(a.cal(), r->copy()); both(a, b); SAME(b.titles(), "Tea");
    r = a.first(); a.st.del(a.cal(), r); both(a, b); a.st.put(a.cal(), r->copy()); both(a, b); SAME(b.titles(), "Tea");
}
TEST(no_network)
{
    TWO; s.run("s.fail = 503"); a.add();
    auto p = a.st.sync_now();
    CHECK(!p.empty()); SAME(a.titles(), "Tea");
    a.st.save();
    calstore::Store again(a.st.dir);
    SAME(again.occurrences(at(2026, 1, 1), at(2026, 2, 1)).size(), (size_t)1);
    s.run("s.fail = None"); CHECK(again.sync_now().empty()); b.said(); SAME(b.titles(), "Tea");
}
TEST(refused)
{
    TWO; a.st.put(a.cal("Holidays"), ical::new_event("Mine", at(2026, 1, 2, 10), at(2026, 1, 2, 11)));
    CHECK(has(a.said(), "taken back")); SAME(a.titles(), "");
}
TEST(calendar_removed_there)
{
    TWO; a.add(); both(a, b); s.run("del s.cals['work']"); a.said();
    SAME(a.st.calendars.size(), (size_t)1); SAME(a.st.calendars[0]->name, "Holidays");
}
TEST(subscribed)
{
    TWO;
    Str e = ical::new_event("New Year", When(Date(2026, 1, 1)), When(Date(2026, 1, 2)))->write();
    replace_file(TMP + "/public.ics", e);
    s.run("s.public = open(" + Str("'") + TMP + "/public.ics', newline='').read()");
    a.st.add(Json::object({ { "kind", calstore::FEED }, { "name", "Days" }, { "url", s.url + "/public.ics" } }));
    SAME(a.said(), ""); SAME(a.titles(), "New Year"); a.said(); a.st.save();
    calstore::Store again(a.st.dir);
    SAME(again.occurrences(at(2026, 1, 1), at(2026, 2, 1)).size(), (size_t)1);
}
TEST(export_and_import)
{
    TWO; a.add(); a.add("Cake");
    auto home = b.st.add_named("Home");
    SAME(b.st.import_text(home, a.st.export_text(*a.cal())), 2); SAME(b.titles(), "Cake, Tea");
}
TEST(sync_on_a_thread)
{
    TWO; a.add();
    bool done = false;
    a.st.sync([&] { done = true; });
    CHECK(spin([&] { return done; }));
    CHECK(a.st.problems.empty() && !a.st.busy); b.said(); SAME(b.titles(), "Tea"); a.st.flush();
}

TEST(where_the_password_may_go)
{
    caldav::Client c("https://caldav.example.com/x", "a", "b");
    CHECK(c.trusted("https://caldav.example.com/y")); CHECK(c.trusted("https://p42-caldav.example.com/")); CHECK(!c.trusted("http://caldav.example.com/"));
    CHECK(!c.trusted("https://example.org/")); CHECK(!c.trusted("https://caldav.example.com.evil.net/"));
    caldav::Client firm("https://dav.firm.co.uk/", "a", "b");
    CHECK(!firm.trusted("https://other.co.uk/")); CHECK(firm.trusted("https://p1.firm.co.uk/"));
    CHECK(!caldav::Client("https://192.168.1.5/", "a", "b").trusted("https://192.168.9.5/"));
}
TEST(addresses)
{
    SAME(caldav::tidy("cloud.example.org"), "https://cloud.example.org/");
    SAME(caldav::tidy("webcal://x.org/a b.ics"), "https://x.org/a%20b.ics");
    SAME(caldav::tidy("http://localhost:5232/u/"), "http://localhost:5232/u/");
    SAME(caldav::tidy("https://me:pw@x.org"), "https://x.org/");
    THROWS(caldav::tidy("https://"));
}
TEST(nobody_there)
{
    Str said;
    try { caldav::Client("http://127.0.0.1:9", "a", "b", 3).calendars(); } catch (const caldav::Failure &e) { said = e.what(); }
    CHECK(has(said, "no connection"));
}
TESTS
