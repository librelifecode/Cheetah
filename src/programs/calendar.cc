/* Calendar: events by the day, the week or the month, on this computer and on servers.  As cheetah/apps/calendar.py.
 *
 * cheetah-calendar                       the window
 * cheetah-calendar --date 2026-05-17     that day
 * cheetah-calendar FILE.ics …            add the events of a file
 * cheetah-calendar webcal://…            subscribe to a published calendar
 * cheetah-calendar --sync                bring everything up to date without a window
 *
 * The data itself is the business of calstore, caldav and ical. */
#include "calstore.h"
#include "ui.h"

#include <pango/pangocairo.h>

using calstore::CalP;
using ical::Occ;
using ical::OccP;

static const char *const VIEWS[] = { "day", "week", "month" };
static const char *const FONT = "Lucida Grande,DejaVu Sans ";
using Pairs = Vec<std::pair<Str, Str>>;
static const Pairs REMIND = { { "-1", "None" }, { "0", "At the time" }, { "300", "5 minutes before" }, { "600", "10 minutes before" }, { "900", "15 minutes before" }, { "1800", "30 minutes before" }, { "3600", "1 hour before" }, { "7200", "2 hours before" }, { "86400", "1 day before" }, { "172800", "2 days before" } };
static const Pairs REMIND_DAY = { { "-1", "None" }, { "-32400", "On the day at 9:00" }, { "54000", "The day before at 9:00" }, { "140400", "2 days before at 9:00" }, { "572400", "1 week before at 9:00" } };
static const Pairs REPEAT = { { "", "Never" }, { "FREQ=DAILY", "Every day" }, { "FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR", "Every weekday" }, { "FREQ=WEEKLY", "Every week" }, { "FREQ=WEEKLY;INTERVAL=2", "Every two weeks" }, { "FREQ=MONTHLY", "Every month" }, { "FREQ=YEARLY", "Every year" } };
static const Pairs SERVERS = { { "Other Server", "" }, { "Nextcloud", "https://your-cloud.example/remote.php/dav/" }, { "Fastmail", "https://caldav.fastmail.com/" }, { "iCloud", "https://caldav.icloud.com/" }, { "mailbox.org", "https://dav.mailbox.org/" }, { "Posteo", "https://posteo.de:8443/" } };
static const Vec<Filter> ICS = { { "Calendars", { "text/calendar", "*.ics" } }, { "All Files", { "*" } } };

static Date today() { return ical::now().date(); }
static int week_start() { Str w = conf.text("calendar", "week_start"); return w == "0" || w == "5" || w == "6" ? w[0] - '0' : first_weekday(); }
static Date begin(Date day) { return day - ((day.weekday() - week_start() + 7) % 7); }
static When at(Date day, int minutes = 0) { return When(day, 0, ical::local()) + (int64_t)minutes * MINUTE; }     // on the wall clock, also when the clocks change
static When here(const When &t) { return t.in(ical::local()); }
static int minutes_of(const When &t) { When h = here(t); return h.hour() * 60 + h.minute(); }

static Str clock_text(const When &t)
{
    if (conf.flag("menubar", "clock_24h")) return t.text("%H:%M");
    return fmt("%d%s %s", t.hour() % 12 ? t.hour() % 12 : 12, t.minute() ? fmt(":%02d", t.minute()) : Str(), t.hour() < 12 ? "am" : "pm");
}
static Str clock_of(int m) { return clock_text(When(Date(2000, 1, 1), (int64_t)m * MINUTE)); }

static Str when_words(const Occ &o)                          // the time of an event in words
{
    Date a = o.first(), b = o.last();
    auto day = [](Date d) { return d.text("%a %-d %b %Y"); };
    if (o.all_day()) return a == b ? day(a) : day(a) + " – " + day(b);
    When s = here(o.start), e = here(o.end);
    if (s.date() == e.date() || (e - s < DAY && e.hour() < 5)) return day(a) + ", " + (s == e ? clock_text(s) : clock_text(s) + " – " + clock_text(e));
    return day(s.date()) + ", " + clock_text(s) + " – " + day(e.date()) + ", " + clock_text(e);
}

static std::optional<Date> read_date(Str text)              // a date as people write them, in the order of the user's own country
{
    static Re ISO("^(\\d{4})-(\\d{1,2})-(\\d{1,2})$");
    text = strip(text);
    try {
        if (Match m = ISO.match(text)) return Date(*to_int(m[1]), *to_int(m[2]), *to_int(m[3]));
        if (text.empty()) return std::nullopt;
        Str first = Date(2001, 2, 3).text("%x");
        size_t three = first.find('3'), two = first.find('2');
        bool dayfirst = (three != Str::npos && two != Str::npos && three < two) || first.starts_with("03");
        return When::naive(read_date_text(text, dayfirst, When(today(), 0).us).us).date();
    } catch (const Trouble &) { return std::nullopt; }
}

static std::optional<int> read_clock(const Str &text)       // 9, 9.30, 9:30pm, 21:00, 2130 -> minutes after midnight
{
    static Re CLOCK("^\\s*(\\d{1,2})(?:[:.h ]?(\\d{2}))?\\s*([ap])?\\.?m?\\.?\\s*$");
    Str low = lower(text);
    Match m = CLOCK.match(low);
    if (!m) return std::nullopt;
    int h = (int)*to_int(m[1]), n = m.took(2) && !m[2].empty() ? (int)*to_int(m[2]) : 0;
    if (!m[3].empty()) {
        if (h < 1 || h > 12) return std::nullopt;
        h = h % 12 + (m[3] == "p" ? 12 : 0);
    }
    if (h < 24 && n < 60) return h * 60 + n;
    return std::nullopt;
}

/* ---- drawing ---- */
static RGB colour(const Str &c)
{
    static Re HEX("^#[0-9a-fA-F]{6}$");
    return HEX.match(c) ? hex(c) : RGB{ .12, .44, .84 };
}
static RGB mix(const RGB &a, const RGB &b, double k) { return { a[0] * (1 - k) + b[0] * k, a[1] * (1 - k) + b[1] * k, a[2] * (1 - k) + b[2] * k }; }
static double bright(const RGB &c) { return .3 * c[0] + .59 * c[1] + .11 * c[2]; }
static std::pair<RGB, RGB> shades(const Str &color, bool chosen)         // (fill, text) of an event
{
    RGB c = colour(color);
    if (chosen) { c = mix(c, { 0, 0, 0 }, .12); return { c, bright(c) < .68 ? RGB{ 1, 1, 1 } : RGB{ 0, 0, 0 } }; }
    if (dark()) return { mix(c, { .13, .13, .14 }, .62), mix(c, { 1, 1, 1 }, .72) };
    return { mix(c, { 1, 1, 1 }, .76), mix(c, { 0, 0, 0 }, .58) };
}
static const Str &colour_of(const Occ &o) { return calstore::calendar_of(o)->color; }
static bool editable(const Occ &o) { return calstore::calendar_of(o)->editable(); }

struct Main;
struct Hit { double x, y, w, h; OccP occ; std::optional<Date> more; };
struct Drag {
    double x = 0, y = 0;
    bool on = false;
    OccP occ;
    Date day, first;
    std::optional<Date> to;
    Str how;
    int m = 0;
    When start, end;
};

/* What the views have in common: writing, finding events under the pointer, the keyboard. */
struct Canvas {
    GtkWidget *w;
    Main *win;
    Vec<Hit> hits;
    std::optional<Drag> drag;
    std::map<std::tuple<Str, double, double, bool, int, int>, Ref<PangoLayout>> lays;
    int W = 0, H = 0;
    RGB line, paper, faint;
    explicit Canvas(Main *win);
    virtual ~Canvas() = default;
    void queue() { gtk_widget_queue_draw(w); }
    int write(cairo_t *cr, const Str &text, double x, double y, double width = 0, double size = 8, bool bold = false, std::optional<RGB> color = std::nullopt, int align = 0, int lines = 1);
    void paint(cairo_t *cr);
    virtual void draw(cairo_t *cr) = 0;
    void block(cairo_t *cr, const OccP &o, double x, double y, double wide, double h, const Str &text, bool left = true, bool right = true, double size = 7.5);
    const Hit *hit(double x, double y) const { for (size_t i = hits.size(); i--;) { auto &h = hits[i]; if (h.x <= x && x < h.x + h.w && h.y <= y && y < h.y + h.h) return &h; } return nullptr; }
    bool tip(int x, int y, GtkTooltip *t);
    bool key(GdkEventKey *e);
    bool press(GdkEventButton *e);
    bool motion(GdkEventMotion *e);
    virtual void hover(double x, double y) {}
    virtual std::pair<Date, std::optional<int>> moment(double x, double y) = 0;
    virtual void grab_at(GdkEventButton *e, const Hit *h, const OccP &o) = 0;
    virtual void drag_to(double x, double y) = 0;
    virtual void release() = 0;
    virtual void create(double x, double y) = 0;
};

struct Month : Canvas {
    static constexpr int TOP = 20, ROW = 16;
    int weeks = 6;
    using Canvas::Canvas;
    std::pair<Date, Date> span();
    struct Cell { double x, y, w, h; };
    Cell cell(int i) const
    {
        int c = i % 7, r = i / 7;
        double x = nearest(c * W / 7.), y = TOP + nearest(r * (H - TOP) / (double)weeks);
        return { x, y, nearest((c + 1) * W / 7.) - x, TOP + nearest((r + 1) * (H - TOP) / (double)weeks) - y };
    }
    Date day_at(double x, double y) { Date a = span().first; return a + (std::min(6, std::max(0, (int)(x * 7 / W))) + 7 * std::min(weeks - 1, std::max(0, (int)((y - TOP) * weeks / (H - TOP))))); }
    void draw(cairo_t *cr) override;
    void week(cairo_t *cr, Date first, int r, const Vec<OccP> &occs);
    void short_one(cairo_t *cr, const OccP &o, double x, double y, double wide);
    void grab_at(GdkEventButton *e, const Hit *h, const OccP &o) override;
    void drag_to(double x, double y) override { drag->day = day_at(x, y); }
    void release() override;
    void create(double x, double y) override;
    std::pair<Date, std::optional<int>> moment(double x, double y) override { return { day_at(x, y), std::nullopt }; }
};

struct Hours : Canvas {                                      // the hours of a day or of seven, under their heads
    static constexpr int LEFT = 48;
    int hour = 44;
    explicit Hours(Main *win);
    int n() const;
    std::pair<Date, Date> span();
    std::pair<double, double> col(int i) const { double wide = (W - LEFT) / (double)n(); double x = nearest(LEFT + i * wide); return { x, nearest(LEFT + (i + 1) * wide) - x }; }
    Date day_at(double x) { return span().first + std::min(n() - 1, std::max(0, (int)((x - LEFT) * n() / (W - LEFT)))); }
    int minute(double y, int step = 15) const { return std::min(1440, std::max(0, (int)nearest(y * 60 / hour / step) * step)); }
    static bool long_one(const Occ &o) { return o.all_day() || o.end - o.start >= DAY; }
    void draw(cairo_t *cr) override;
    void day(cairo_t *cr, Date d, int i, const OccP &moving);
    bool edge(const Hit *h, double y) const { return h && h->occ && editable(*h->occ) && y > h->y + h->h - 6; }
    void hover(double x, double y) override;
    void grab_at(GdkEventButton *e, const Hit *h, const OccP &o) override;
    void drag_to(double x, double y) override;
    void release() override;
    void create(double x, double y) override;
    std::pair<Date, std::optional<int>> moment(double x, double y) override { return { day_at(x), (int)(y / hour * 2) * 30 }; }
};

struct Heads : Canvas {                                      // the names of the days, and what lasts all day
    static constexpr int ROW = 17, MOST = 6;
    struct Placed { OccP o; int lane, c, e; };
    Vec<Placed> placed;
    using Canvas::Canvas;
    std::pair<double, double> col(int i);
    void draw(cairo_t *cr) override;
    void lanes();
    Date day_at(double x);
    void grab_at(GdkEventButton *e, const Hit *h, const OccP &o) override;
    void drag_to(double x, double y) override { drag->to = day_at(x); }
    void release() override;
    void create(double x, double y) override;
    std::pair<Date, std::optional<int>> moment(double x, double y) override { return { day_at(x), std::nullopt }; }
};

static void show_layout_text(GtkWidget *w, cairo_t *cr, const Str &s, const Str &font, const RGB &c, double x, double y, bool centre)
{
    auto l = own(gtk_widget_create_pango_layout(w, s.c_str()));
    PangoFontDescription *f = pango_font_description_from_string(font.c_str());
    pango_layout_set_font_description(l, f); pango_font_description_free(f);
    rgb(cr, c);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    cairo_move_to(cr, centre ? x - tw / 2. : x, y); pango_cairo_show_layout(cr, l); cairo_new_path(cr);
}

struct Small {                                               // a month to pick a day from
    GtkWidget *w;
    Date month, day;
    std::function<void(Date)> pick;
    std::function<std::set<int>(Date, Date)> busy;
    int W = 168;
    Small(Date d, std::function<void(Date)> p, std::function<std::set<int>(Date, Date)> b = nullptr) : month(d.with_day(1)), day(d), pick(std::move(p)), busy(std::move(b))
    {
        w = gtk_drawing_area_new();
        gtk_widget_set_size_request(w, 168, 142);
        gtk_widget_add_events(w, GDK_BUTTON_PRESS_MASK | GDK_SCROLL_MASK);
        on(w, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); });
        on(w, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { press(e); return true; });
        on(w, "scroll-event", [this](GtkWidget *, GdkEventScroll *e) { turn(e->direction == GDK_SCROLL_UP ? -1 : e->direction == GDK_SCROLL_DOWN ? 1 : 0); return true; });
        on(w, "destroy", [this] { delete this; });
    }
    void show_day(Date d) { day = d; month = d.with_day(1); gtk_widget_queue_draw(w); }
    void turn(int n) { month = (month.with_day(15) + n * 30).with_day(1); gtk_widget_queue_draw(w); }
    void draw(cairo_t *cr)
    {
        W = gtk_widget_get_allocated_width(w);
        double k = W / 7.;
        Date a = begin(month), now = today();
        RGB gray = dark() ? RGB{ .6, .6, .63 } : RGB{ .5, .52, .56 };
        auto put = [&](const Str &s, double x, double y, const RGB &c, bool bold = false) { show_layout_text(w, cr, s, Str(FONT) + (bold ? "Bold " : "") + "8", c, x, y, true); };
        put(month.text("%B %Y"), W / 2., 2, ink(), true);
        rgb(cr, gray);
        for (auto [x, s] : { std::pair{ 12., -1 }, { W - 12., 1 } }) { cairo_move_to(cr, x + 3.5 * s, 9); cairo_line_to(cr, x - 3 * s, 5); cairo_line_to(cr, x - 3 * s, 13); cairo_close_path(cr); cairo_fill(cr); }
        std::set<int> marks = busy ? busy(a, a + 42) : std::set<int>();
        for (int i = 0; i < 7; i++) put(cut((a + i).text("%a"), 0, 2), (i + .5) * k, 20, gray);
        for (int i = 0; i < 42; i++) {
            Date d = a + i;
            double x = (i % 7 + .5) * k, y = 36 + i / 7 * 17;
            if (d == day) { rounded(cr, x - 10, y - 1, 20, 16, 7); rgb(cr, accent_rgb()); cairo_fill(cr); }
            else if (d == now) { rounded(cr, x - 9.5, y - .5, 19, 15, 7); rgb(cr, accent_rgb()); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
            put(std::to_string(d.day()), x, y, d == day ? RGB{ 1, 1, 1 } : d.month() == month.month() ? ink() : gray, marks.count(d.o));
        }
    }
    void press(GdkEventButton *e)
    {
        if (e->y < 18) turn(e->x < 30 ? -1 : e->x > W - 30 ? 1 : 0);
        else if (e->y > 35) pick(begin(month) + (std::min(6, (int)(e->x * 7 / W)) + 7 * std::min(5, (int)((e->y - 35) / 17))));
    }
};

struct Switch {                                              // Day, Week, Month in one control
    GtkWidget *w;
    Main *win;
    std::optional<int> down;
    explicit Switch(Main *win);
    void hold(std::optional<int> k) { down = k; gtk_widget_queue_draw(w); }
    void draw(cairo_t *cr);
};

/* ---- the sheet for one event ---- */
struct DateField {
    GtkWidget *w;
    std::function<void(Date, Date)> told;
    Date last;
    DateField(Date d, std::function<void(Date, Date)> changed = nullptr) : told(std::move(changed)), last(d)
    {
        w = mk(GTK_TYPE_ENTRY, { { "width-chars", 14 }, { "activates-default", true } });
        gtk_entry_set_icon_from_icon_name(GTK_ENTRY(w), GTK_ENTRY_ICON_SECONDARY, "pan-down-symbolic");
        on(w, "icon-press", [this] { open(); });
        on(w, "focus-out-event", [this] { set_day(day().value_or(last)); });
        set_day(d);
    }
    std::optional<Date> day() const { return read_date(entry_text(w)); }
    void set_day(Date d)
    {
        Date old = last;
        last = d; set_entry(w, d.text("%x"));
        if (d != old && told) told(old, d);
    }
    void open()
    {
        GtkWidget *p = gtk_popover_new(w);
        auto *m = new Small(day().value_or(last), [this, p](Date d) { set_day(d); gtk_popover_popdown(GTK_POPOVER(p)); });
        margins(m->w, 8, 8, 8, 8); gtk_container_add(GTK_CONTAINER(p), m->w); gtk_widget_show(m->w); gtk_popover_popup(GTK_POPOVER(p));
    }
};

struct TimeField {
    GtkWidget *w;
    std::function<void(int, int)> told;
    int last;
    TimeField(int m, std::function<void(int, int)> changed = nullptr) : told(std::move(changed)), last(m)
    {
        w = mk(GTK_TYPE_ENTRY, { { "width-chars", 8 }, { "activates-default", true } });
        on(w, "focus-out-event", [this] { set_minutes(minutes().value_or(last)); });
        set_minutes(m);
    }
    std::optional<int> minutes() const { return read_clock(entry_text(w)); }
    void set_minutes(int m)
    {
        int old = last;
        last = m; set_entry(w, clock_of(m));
        if (m != old && told) told(old, m);
    }
};

static GtkWidget *combo(const Pairs &pairs, const Str *active = nullptr)
{
    GtkWidget *c = gtk_combo_box_text_new();
    for (auto &[k, t] : pairs) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), k.c_str(), t.c_str());
    if (active) gtk_combo_box_set_active_id(GTK_COMBO_BOX(c), active->c_str());
    return c;
}
static GtkWidget *combo(const Pairs &pairs, const Str &active) { return combo(pairs, &active); }
static Str chosen_id(GtkWidget *c) { const char *s = gtk_combo_box_get_active_id(GTK_COMBO_BOX(c)); return s ? s : ""; }

using Wanted = std::map<Str, Str>;

struct Sheet {                                               // a new event, or one to look at and change
    GtkWidget *d;
    Main *win;
    OccP occ;
    bool may, all_day, many = false;
    Str rule, alarm0;
    std::optional<Date> until;
    int count = 0;
    GtkWidget *title, *place, *link, *whole, *cal, *repeat, *ends, *times, *word, *alarm, *notes, *tail;
    std::unique_ptr<DateField> d1, d2, stop_day;
    std::unique_ptr<TimeField> t1, t2;
    Sheet(Main *win, OccP occ, When start = When(), When end = When());
    struct Apart { Str base; int count; std::optional<Date> until; };
    static Apart take_apart(const Str &rule);               // the rule without its end, the count, the last day
    void look();
    void fill_alarm();
    void follow_time(int old, int fresh);
    Str rule_now();
    void done(int r);
    void destroy() { gtk_widget_destroy(d); }
};

/* ---- the window ---- */
struct Calendar;

struct Main : Window {
    Calendar *cal_app;
    calstore::Store &store;
    Str kind;
    Date day;
    OccP chosen, clip;
    struct Undone { CalP cal; Str uid; std::optional<Str> before; CalP old; std::optional<Str> after; };
    Vec<Undone> undone, redone;
    CalP selected;
    calstore::Account acc;
    Switch *sw;
    GtkWidget *when_label, *search, *list, *side, *rule_line, *stack, *table, *note, *more, *spin, *foot, *scroll;
    Small *small;
    Month *month;
    Heads *heads;
    Hours *hours;
    Ref<GtkListStore> found;
    Vec<OccP> hits;
    double wheeled = 0;
    std::pair<Date, std::optional<int>> spot;
    std::function<void()> listener;
    int watching = 0;
    guint tick_id = 0;
    Date seen;
    std::optional<Str> listed;
    struct Row { calstore::CalP cal; calstore::Account acc; };

    explicit Main(Calendar *app);
    ~Main() override;
    void destroyed() override;
    void minute();
    /* looking */
    Vec<OccP> occurrences(Date a, Date b) { return store.occurrences(at(a), at(b)); }
    std::set<int> busy_days(Date a, Date b);
    Canvas *canvas() { return kind == "month" ? (Canvas *)month : hours; }
    std::pair<Date, Date> span() { return kind == "month" ? month->span() : hours->span(); }
    int bar_width() { return gtk_widget_get_allocated_width(scroll) - gtk_widget_get_allocated_width(hours->w); }
    bool is_chosen(const Occ &o) const { return chosen && chosen->key() == o.key(); }
    void refresh();
    void redraw();
    void can();
    void choose(OccP o) { chosen = o; redraw(); }
    void go(Date d) { day = std::min(std::max(d, Date(1900, 1, 1)), Date(2199, 12, 31)); redraw(); }
    void turn(int n);
    bool wheel(GdkEventScroll *e);
    void next_event(int n);
    void reveal(const Occ &o);
    void to_hours();
    void set_view(const Str &k);
    void show_day(Date d) { go(d); set_view("day"); }
    void act_today() { chosen = nullptr; go(today()); if (kind != "month") to_hours(); }
    void act_sidebar();
    void act_find();
    void act_go_to();
    void look_for();
    void to_found();
    void show_found(OccP o);
    /* calendars at the side */
    void fill_list();
    Row *row_of(GtkListBoxRow *r) { return r ? (Row *)g_object_get_data(G_OBJECT(r), "what") : nullptr; }
    CalP default_calendar();
    void toggle(const CalP &c) { c->shown = !c->shown; store.changed(); }
    bool list_key(GdkEventKey *e);
    bool list_press(GdkEventButton *e);
    static Items adding() { return { { "New Calendar…", "win.new-calendar" }, { "Subscribe…", "win.subscribe" }, nullptr, { "Add Account…", "win.add-account" } }; }
    void act_only();
    void card(const Str &title, CalP cal = nullptr);
    void act_remove_calendar();
    void forget(const calstore::Calendar *c);
    void act_export();
    /* servers */
    void act_add_account();
    void try_account(const Str &url, const Str &user, const Str &pw, bool sure = false);
    void tried(calstore::Account a, size_t got, const Str &bad, bool kept);
    void act_subscribe(const Str &url = "");
    void subscribe(const Str &url);
    void act_password();
    void act_remove_account();
    void details();
    /* events */
    bool context(Canvas *c, OccP o, std::pair<Date, std::optional<int>> moment, GdkEventButton *e);
    void act_new_here();
    void act_paste_here() { day = spot.first; act_paste(); }
    void act_new();
    void new_event(When start, std::optional<When> end = std::nullopt);
    void new_event(Date d) { new_event(When(d)); }
    void act_info() { if (chosen) new Sheet(this, chosen); }
    void act_delete();
    bool in_text() { GtkWidget *f = gtk_window_get_focus(w); return f && (GTK_IS_EDITABLE(f) || GTK_IS_TEXT_VIEW(f)); }
    void act_copy() override;
    void act_cut() override;
    void act_paste() override;
    void put(const CalP &cal, const ical::ResP &res, const ical::ResP &before = nullptr, const CalP &old = nullptr);
    void swap(Vec<Undone> &a, Vec<Undone> &b, bool back);
    static bool fresh(const Occ &o);
    static OccP twin(const Occ &o);
    void which(const OccP &o, const char *what, std::function<void(Str)> done, bool later = false);
    void change(const OccP &o, When start, When end);
    void delete_one(const OccP &o);
    void settle();
    void save_event(OccP o, const CalP &cal, When start, When end, const Wanted &want, const Str &rule, std::optional<int64_t> alarm, bool keep_alarm);
};

struct Calendar : App {
    Main *window = nullptr;
    Window *options = nullptr;
    std::unique_ptr<calstore::Store> store_;
    std::optional<When> synced;
    guint timer = 0;
    Calendar()
    {
        ident = "org.cheetah.Calendar"; name = "Calendar"; icon = "cheetah-calendar"; blurb = "Your days, on this computer and on calendar servers.";
        has_preferences = true; help_topic = "calendar";
        create(G_APPLICATION_HANDLES_COMMAND_LINE);
    }
    calstore::Store &store() { if (!store_) store_ = std::make_unique<calstore::Store>(); return *store_; }
    Items menus() override;
    void startup() override { css("#calendar-bar button { padding-left: 9px; padding-right: 9px; }"); }
    int command_line(GApplicationCommandLine *cl, const Strs &args) override;
    Main *open_window();
    void act_preferences() override;
    bool servers() { auto &s = store(); return !s.accounts.empty() || std::any_of(s.calendars.begin(), s.calendars.end(), [](const CalP &c) { return c->kind == calstore::FEED; }); }
    void sync(std::function<void()> done = nullptr, bool ask = true);
    void schedule();
    void quietly();
    void open_items(const Strs &paths);
};

/* ---- the canvas ---- */
Canvas::Canvas(Main *m) : win(m)
{
    w = gtk_drawing_area_new();
    gtk_widget_set_can_focus(w, true);
    gtk_widget_add_events(w, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_KEY_PRESS_MASK);
    gtk_widget_set_has_tooltip(w, true);
    on(w, "draw", [this](GtkWidget *, cairo_t *cr) { paint(cr); });
    on(w, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return press(e); });
    on(w, "motion-notify-event", [this](GtkWidget *, GdkEventMotion *e) { return motion(e); });
    on(w, "button-release-event", [this] { release(); return true; });
    on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return key(e); });
    on(w, "query-tooltip", [this](GtkWidget *, int x, int y, bool, GtkTooltip *t) { return tip(x, y, t); });
    on(w, "focus-in-event", [this] { queue(); });
    on(w, "focus-out-event", [this] { queue(); });
}

int Canvas::write(cairo_t *cr, const Str &text, double x, double y, double width, double size, bool bold, std::optional<RGB> color, int align, int lines)
{
    auto k = std::tuple{ text, width, size, bold, align, lines };
    auto i = lays.find(k);
    if (i == lays.end()) {
        if (lays.size() > 600) lays.clear();
        auto l = own(gtk_widget_create_pango_layout(w, text.c_str()));
        PangoFontDescription *f = pango_font_description_from_string((Str(FONT) + (bold ? "Bold " : "") + real_text(size)).c_str());
        pango_layout_set_font_description(l, f); pango_font_description_free(f);
        if (width) { pango_layout_set_width(l, (int)(std::max(1., width) * PANGO_SCALE)); pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END); pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR); pango_layout_set_height(l, -lines); }
        PangoAttrList *t = pango_attr_list_new(); pango_attr_list_insert(t, pango_attr_insert_hyphens_new(false)); pango_layout_set_attributes(l, t); pango_attr_list_unref(t);
        pango_layout_set_alignment(l, align == 0 ? PANGO_ALIGN_LEFT : align == 1 ? PANGO_ALIGN_CENTER : PANGO_ALIGN_RIGHT);
        i = lays.emplace(k, l).first;
    }
    rgb(cr, color ? *color : ink()); cairo_move_to(cr, x, y); pango_cairo_show_layout(cr, i->second); cairo_new_path(cr);
    int tw, th;
    pango_layout_get_pixel_size(i->second, &tw, &th);
    return th;
}

void Canvas::paint(cairo_t *cr)
{
    hits.clear();
    W = gtk_widget_get_allocated_width(w); H = gtk_widget_get_allocated_height(w);
    if (dark()) { line = { .30, .30, .32 }; paper = { .13, .13, .14 }; faint = { .55, .55, .58 }; } else { line = { .80, .82, .85 }; paper = { 1, 1, 1 }; faint = { .52, .54, .58 }; }
    rgb(cr, paper); cairo_paint(cr); cairo_set_line_width(cr, 1);
    draw(cr);
}

void Canvas::block(cairo_t *cr, const OccP &o, double x, double y, double wide, double h, const Str &text, bool left, bool right, double size)
{
    bool sel = win->is_chosen(*o);
    auto [fill, col] = shades(colour_of(*o), sel);
    cairo_save(cr); cairo_rectangle(cr, x, y, wide, h); cairo_clip(cr);
    rounded(cr, x - (left ? 0 : 8), y, wide + (left ? 0 : 8) + (right ? 0 : 8), h, std::min(4., h / 2)); rgb(cr, fill); cairo_fill(cr);
    if (left && !sel) { cairo_rectangle(cr, x, y, 3, h); rgb(cr, colour(colour_of(*o))); cairo_fill(cr); }
    int n = std::max(1, (int)std::floor((h - 2) / (size * 1.75)));
    write(cr, text, x + 6, y + (h > 17 ? 1 : (h - size * 1.75) / 2), wide - 8, size, false, col, 0, n);
    cairo_restore(cr);
    hits.push_back({ x, y, wide, h, o, std::nullopt });
}

bool Canvas::tip(int x, int y, GtkTooltip *t)
{
    const Hit *h = drag ? nullptr : hit(x, y);
    if (!h || !h->occ) return false;
    Str where = h->occ->comp->text("LOCATION");
    gtk_tooltip_set_text(t, (h->occ->title() + "\n" + when_words(*h->occ) + (where.empty() ? "" : "\n" + where)).c_str());
    return true;
}

bool Canvas::key(GdkEventKey *e)
{
    guint k = e->keyval;
    if (e->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK)) return false;
    if (k == GDK_KEY_Escape && drag) { drag.reset(); queue(); return true; }
    int step = k == GDK_KEY_Left ? -1 : k == GDK_KEY_Right ? 1 : k == GDK_KEY_Up ? -7 : k == GDK_KEY_Down ? 7 : 0;
    if (step) {
        if (std::abs(step) == 7 && win->kind != "month") win->next_event(step > 0 ? 1 : -1);
        else { win->choose(nullptr); win->go(win->day + step); }
    } else if (k == GDK_KEY_Page_Up || k == GDK_KEY_Page_Down) win->turn(k == GDK_KEY_Page_Down ? 1 : -1);
    else if (k == GDK_KEY_Home) win->act_today();
    else if (k == GDK_KEY_plus || k == GDK_KEY_minus) win->next_event(k == GDK_KEY_plus ? 1 : -1);
    else if ((k == GDK_KEY_Delete || k == GDK_KEY_BackSpace) && win->chosen) win->act_delete();
    else if (k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) { if (win->chosen) win->act_info(); else win->act_new(); }
    else return false;
    return true;
}

bool Canvas::press(GdkEventButton *e)
{
    gtk_widget_grab_focus(w);
    const Hit *found = hit(e->x, e->y);
    std::optional<Hit> h = found ? std::optional<Hit>(*found) : std::nullopt;       // the list is made anew when drawn
    OccP o = h ? h->occ : nullptr;
    if (h && h->more) { win->show_day(*h->more); return true; }         // “3 more”
    if (e->button == 3) return win->context(this, o, moment(e->x, e->y), e);
    if (e->button != 1) return false;
    win->choose(o);
    if (e->type == GDK_2BUTTON_PRESS) {
        drag.reset();
        if (o) win->act_info(); else create(e->x, e->y);
    } else if (e->type == GDK_BUTTON_PRESS) grab_at(e, h ? &*h : nullptr, o);
    return true;
}

bool Canvas::motion(GdkEventMotion *e)
{
    if (drag && !drag->on && std::max(std::fabs(e->x - drag->x), std::fabs(e->y - drag->y)) > 5) drag->on = true;
    if (drag && drag->on) { drag_to(e->x, e->y); queue(); }
    else if (!drag) hover(e->x, e->y);
    return (bool)drag;
}

/* ---- the month ---- */
std::pair<Date, Date> Month::span()
{
    Date a = begin(win->day.with_day(1)), last = (win->day.with_day(28) + 4).with_day(1) - 1;
    weeks = (begin(last) - a) / 7 + 1;
    return { a, a + weeks * 7 };
}

void Month::draw(cairo_t *cr)
{
    auto [a, b] = span();
    int shown = win->day.month();
    Date now = today();
    for (int i = 0; i < 7; i++) write(cr, (a + i).text(W > 620 ? "%A" : "%a"), i * W / 7., 4, W / 7., 8, true, faint, 1);
    for (int i = 0; i < weeks * 7; i++) {
        Date d = a + i;
        Cell c = cell(i);
        if (d.month() != shown || d == win->day || d.weekday() > 4) {
            cairo_rectangle(cr, c.x, c.y, c.w, c.h);
            rgb(cr, d == win->day ? mix(paper, accent_rgb(), .16) : mix(paper, { .5, .52, .56 }, d.month() != shown ? .13 : .05)); cairo_fill(cr);
        }
        Str s = d.day() > 1 ? std::to_string(d.day()) : d.text("%-d %b");
        if (d == now) {
            cairo_new_path(cr); rounded(cr, c.x + c.w - 23, c.y + 2, 20, 15, 7); rgb(cr, accent_rgb()); cairo_fill(cr);
            write(cr, std::to_string(d.day()), c.x + c.w - 23, c.y + 2.5, 20, 8, true, RGB{ 1, 1, 1 }, 1);
        } else write(cr, s, c.x, c.y + 2, c.w - 6, 8, false, d.month() != shown ? std::optional<RGB>(faint) : std::nullopt, 2);
    }
    rgb(cr, line);
    for (int i = 1; i < 7; i++) { double x = nearest(i * W / 7.) + .5; cairo_move_to(cr, x, TOP); cairo_line_to(cr, x, H); }
    for (int r = 0; r < weeks; r++) { double y = cell(r * 7).y + .5; cairo_move_to(cr, 0, y); cairo_line_to(cr, W, y); }
    cairo_stroke(cr);
    Vec<OccP> occs = win->occurrences(a, b);
    for (int r = 0; r < weeks; r++) {
        Vec<OccP> in;
        for (auto &o : occs) if (o->first() < a + (r + 1) * 7 && o->last() >= a + r * 7) in.push_back(o);
        week(cr, a + r * 7, r, in);
    }
    if (drag && drag->on) {
        Cell c = cell(drag->day - a);
        cairo_rectangle(cr, c.x + 1.5, c.y + 1.5, c.w - 2, c.h - 2); rgb(cr, accent_rgb()); cairo_set_line_width(cr, 2); cairo_stroke(cr);
    } else if (gtk_widget_has_focus(w) && !win->chosen) {
        Cell c = cell(win->day - a);
        cairo_rectangle(cr, c.x + 1.5, c.y + 1.5, c.w - 2, c.h - 2); rgba(cr, accent_rgb(), .55); cairo_stroke(cr);
    }
}

void Month::week(cairo_t *cr, Date first, int r, const Vec<OccP> &occs)
{
    Vec<OccP> lanes[7];                                     // per day: the event in each lane
    auto longer = [](const Occ &o) { return o.all_day() || o.end - o.start >= DAY; };       // a late evening belongs to the day it began
    Vec<OccP> order;
    for (auto &o : occs) if (longer(*o) || o->first() >= first) order.push_back(o);
    std::stable_sort(order.begin(), order.end(), [&](const OccP &x, const OccP &y) {
        bool lx = longer(*x), ly = longer(*y);
        if (lx != ly) return lx;
        Date fx = std::max(x->first(), first), fy = std::max(y->first(), first);
        if (fx != fy) return fx < fy;
        int sx = lx ? -(x->last() - x->first()) : 0, sy = ly ? -(y->last() - y->first()) : 0;
        if (sx != sy) return sx < sy;
        return ical::before(x, y);
    });
    for (auto &o : order) {
        int a = std::max(0, o->first() - first), b = std::min(6, (longer(*o) ? o->last() : o->first()) - first);
        size_t n = 0;
        for (;; n++) { bool free = true; for (int c = a; c <= b; c++) free &= lanes[c].size() <= n || !lanes[c][n]; if (free) break; }
        for (int c = a; c <= b; c++) { if (lanes[c].size() < n + 1) lanes[c].resize(n + 1); lanes[c][n] = o; }
    }
    int room = std::max(0, (int)std::floor((cell(r * 7).h - 19) / ROW));
    auto kept = [&](int c) { return (int)lanes[c].size() <= room ? room : room - 1; };
    for (int c = 0; c < 7; c++) {
        Cell at_ = cell(r * 7 + c);
        double x = at_.x, y = at_.y + 18, wide = at_.w;
        int keep = kept(c);
        for (int n = 0; n < std::min((int)lanes[c].size(), std::max(0, keep)); n++) {
            OccP o = lanes[c][n];
            if (!o) continue;
            if (!longer(*o)) short_one(cr, o, x + 2, y + n * ROW, wide - 4);
            else if (c == 0 || !(n < (int)lanes[c - 1].size() && lanes[c - 1][n] == o) || n >= kept(c - 1)) {     // draw it whole, from where it can first be seen
                int e = c;
                while (e < 6 && n < (int)lanes[e + 1].size() && lanes[e + 1][n] == o && n < kept(e + 1)) e++;
                Cell last = cell(r * 7 + e);
                Date s = first + c;
                block(cr, o, x + 2, y + n * ROW, last.x + last.w - x - 4, ROW - 2, (!o->all_day() && s == o->first() ? clock_text(here(o->start)) + "  " : Str()) + o->title(), s <= o->first(), first + e >= o->last());
            }
        }
        int hidden = 0;
        for (int n = std::max(0, keep); n < (int)lanes[c].size(); n++) if (lanes[c][n]) hidden++;
        if (hidden && keep >= 0) {
            write(cr, fmt("%d more…", hidden), x + 6, y + keep * ROW, wide - 8, 7.5, false, faint);
            hits.push_back({ x, y + keep * ROW, wide, (double)ROW, nullptr, first + c });
        }
    }
}

void Month::short_one(cairo_t *cr, const OccP &o, double x, double y, double wide)
{
    bool sel = win->is_chosen(*o);
    RGB c = colour(colour_of(*o));
    if (sel) { rounded(cr, x, y, wide, ROW - 2, 4); rgb(cr, shades(colour_of(*o), true).first); cairo_fill(cr); }
    cairo_arc(cr, x + 6, y + 7, 3, 0, 7); rgb(cr, sel ? RGB{ 1, 1, 1 } : c); cairo_fill(cr);
    Str t = clock_text(here(o->start));
    int n = 0;
    std::optional<RGB> col = sel ? std::optional<RGB>(shades(colour_of(*o), true).second) : std::nullopt;
    if (wide > 95) { n = length(t) < 6 ? 36 : 50; write(cr, t, x + 12, y, n + 6, 7.5, false, col ? col : std::optional<RGB>(faint)); }
    write(cr, o->title(), x + 12 + n, y, wide - 14 - n, 7.5, false, col);
    hits.push_back({ x, y, wide, (double)ROW - 2, o, std::nullopt });
}

void Month::grab_at(GdkEventButton *e, const Hit *, const OccP &o)
{
    Date d = day_at(e->x, e->y);
    if (!o) win->go(d);
    else if (editable(*o)) { drag = Drag{}; drag->x = e->x; drag->y = e->y; drag->occ = o; drag->day = d; drag->first = d; }
}

void Month::release()
{
    auto d = drag;
    drag.reset();
    if (d && d->on) {
        int n = d->day - d->first;
        queue();
        if (n) win->change(d->occ, d->occ->start + n * DAY, d->occ->end + n * DAY);
    }
}

void Month::create(double x, double y) { win->new_event(day_at(x, y)); }

/* ---- the hours ---- */
Hours::Hours(Main *m) : Canvas(m) { gtk_widget_set_size_request(w, -1, 24 * hour + 1); }
int Hours::n() const { return win->kind == "day" ? 1 : 7; }
std::pair<Date, Date> Hours::span() { Date a = n() == 1 ? win->day : begin(win->day); return { a, a + n() }; }

void Hours::draw(cairo_t *cr)
{
    auto [a, b] = span();
    When now = ical::now();
    for (int i = 0; i < n(); i++) {
        auto [x, wide] = col(i);
        Date d = a + i;
        if (d.weekday() > 4 || (d == now.date() && n() > 1)) {
            cairo_rectangle(cr, x, 0, wide, H); rgb(cr, d == now.date() ? mix(paper, accent_rgb(), .07) : mix(paper, { .5, .52, .56 }, .06)); cairo_fill(cr);
        }
    }
    int early = conf.whole("calendar", "day_start") * hour;
    cairo_rectangle(cr, LEFT, 0, W, early); cairo_rectangle(cr, LEFT, 18 * hour, W, 6 * hour); cairo_set_source_rgba(cr, .5, .52, .56, .07); cairo_fill(cr);
    for (int h = 0; h < 24; h++) {
        double y = h * hour + .5;
        rgb(cr, line); cairo_move_to(cr, LEFT - 5, y); cairo_line_to(cr, W, y); cairo_stroke(cr);
        rgba(cr, line, .5); cairo_move_to(cr, LEFT, y + hour / 2); cairo_line_to(cr, W, y + hour / 2); cairo_stroke(cr);
        if (h) write(cr, clock_text(at(a, h * 60)), 0, y - 7, LEFT - 8, 7.5, false, faint, 2);
    }
    rgb(cr, line);
    for (int i = 0; i < n(); i++) { double x = col(i).first + .5; cairo_move_to(cr, x, 0); cairo_line_to(cr, x, H); }
    cairo_stroke(cr);
    OccP moving = drag && drag->on && drag->occ ? drag->occ : nullptr;
    for (int i = 0; i < n(); i++) day(cr, a + i, i, moving);
    if (a <= now.date() && now.date() < b) {
        auto [x, wide] = col(now.date() - a);
        double y = minutes_of(now) * hour / 60. + .5;
        cairo_set_source_rgb(cr, .85, .16, .12); cairo_move_to(cr, x, y); cairo_line_to(cr, x + wide, y); cairo_set_line_width(cr, 1.5); cairo_stroke(cr);
        cairo_arc(cr, x, y, 3.5, 0, 7); cairo_fill(cr); cairo_set_line_width(cr, 1);
    }
    if (drag && drag->on) {
        CalP d_cal = win->default_calendar();
        if (!d_cal && !win->store.calendars.empty()) d_cal = win->store.calendars[0];
        RGB c = colour(moving ? colour_of(*moving) : d_cal ? d_cal->color : Str());
        When s = drag->start, e = drag->end;
        for (int i = 0; i < n(); i++) {
            Date d = a + i;
            When t0 = std::max(s, at(d)), t1 = std::min(e, at(d + 1));
            if (t0 >= t1) continue;
            auto [x, wide] = col(i);
            auto down = [&](const When &t) { return (double)(t.us - When(d, 0).us) / SECOND / 3600 * hour; };
            double y0 = down(t0), y1 = down(t1);
            rounded(cr, x + 1.5, y0 + .5, wide - 4, std::max(12., y1 - y0) - 1, 5); rgba(cr, c, .35); cairo_fill_preserve(cr); rgb(cr, c); cairo_stroke(cr);
            write(cr, clock_text(s) + " – " + clock_text(e), x + 6, y0 + 2, wide - 8, 7.5, true);
        }
    }
}

void Hours::day(cairo_t *cr, Date d, int i, const OccP &moving)
{
    When lo = at(d), hi = at(d + 1);
    auto [x, wide] = col(i);
    wide -= 6;
    auto m = [&](const When &t) { return t >= hi ? 1440 : t > lo ? minutes_of(t) : 0; };
    struct Span { int s, e; OccP o; };
    Vec<Span> spans;
    auto [a, b] = span();
    for (auto &o : win->occurrences(a, b)) {
        if (long_one(*o) || !(o->start < hi && (o->end > lo || (o->start == o->end && o->end >= lo)))) continue;
        When s = std::max(o->start, lo), e = std::min(o->end, hi);
        spans.push_back({ m(s), std::max(m(e), std::min(1440, m(s) + 25)), o });
    }
    Vec<Vec<Span>> groups;
    int end = -1;
    std::stable_sort(spans.begin(), spans.end(), [](const Span &p, const Span &q) { return p.s != q.s ? p.s < q.s : p.e > q.e; });
    for (auto &s : spans) {
        if (s.s >= end) groups.emplace_back();
        groups.back().push_back(s); end = std::max(end, s.e);
    }
    for (auto &g : groups) {                                 // side by side where they meet
        Vec<int> cols;
        Vec<std::pair<Span, int>> put;
        for (auto &s : g) {
            size_t k = 0;
            while (k < cols.size() && cols[k] > s.s) k++;
            if (k == cols.size()) cols.push_back(0);
            cols[k] = s.e; put.push_back({ s, (int)k });
        }
        for (auto &[s, k] : put) {
            const OccP &o = s.o;
            if (moving && o->key() == moving->key() && o->comp == moving->comp && o->start == moving->start) continue;
            double y0 = s.s * hour / 60., y1 = s.e * hour / 60., each = wide / (double)cols.size();
            Str where = o->comp->text("LOCATION");
            Str t = y1 - y0 < 28 ? o->title() : o->title() + "\n" + clock_text(here(o->start)) + (each > 90 ? " – " + clock_text(here(o->end)) : Str()) + (!where.empty() && y1 - y0 > 45 ? "\n" + where : Str());
            block(cr, o, x + 1 + nearest(k * each), nearest(y0) + 1, nearest(each) - 1, std::max(12., (double)nearest(y1 - y0) - 2), t, o->start >= lo, true, each > 60 ? 8 : 7);
        }
    }
}

void Hours::hover(double x, double y)
{
    GdkWindow *g = gtk_widget_get_window(w);
    if (!g) return;
    Ref<GdkCursor> c = edge(hit(x, y), y) ? own(gdk_cursor_new_from_name(gtk_widget_get_display(w), "ns-resize")) : Ref<GdkCursor>();
    gdk_window_set_cursor(g, c);
}

void Hours::grab_at(GdkEventButton *e, const Hit *h, const OccP &o)
{
    Date d = day_at(e->x);
    bool end = edge(h, e->y);
    win->go(d);
    if (o && !editable(*o)) return;
    drag = Drag{};
    drag->x = e->x; drag->y = e->y; drag->occ = o; drag->how = end ? "end" : o ? "move" : "new"; drag->day = d; drag->m = minute(e->y, !o ? 30 : 15);
    if (o) { drag->start = here(o->start); drag->end = here(o->end); }
}

void Hours::drag_to(double x, double y)
{
    Drag &d = *drag;
    int m = minute(y);
    Date on_day = day_at(x);
    if (d.how == "new") { int a = std::min(d.m, m), b = std::max(d.m, m); d.start = at(d.day, a); d.end = at(d.day, std::max(b, a + 15)); }
    else if (d.how == "end") d.end = std::max(here(d.occ->start) + 15 * MINUTE, at(on_day, m));
    else { int64_t n = (int64_t)(on_day - d.day) * DAY + (int64_t)(m - d.m) * MINUTE; d.start = here(d.occ->start) + n; d.end = here(d.occ->end) + n; }
}

void Hours::release()
{
    auto d = drag;
    drag.reset();
    if (d && d->on) {
        queue();
        if (!d->occ) win->new_event(d->start, d->end);
        else if (!(d->start == d->occ->start && d->end == d->occ->end)) win->change(d->occ, d->start, d->end);
    }
}

void Hours::create(double x, double y) { When t = at(day_at(x), (int)(y / hour * 2) * 30); win->new_event(t, t + 60 * MINUTE); }

/* ---- the heads ---- */
std::pair<double, double> Heads::col(int i)
{
    int n = win->hours->n(), L = Hours::LEFT;
    double wide = W - win->bar_width();
    double x = nearest(L + i * (wide - L) / n);
    return { x, nearest(L + (i + 1) * (wide - L) / n) - x };
}

void Heads::draw(cairo_t *cr)
{
    Date a = win->hours->span().first;
    int n = win->hours->n(), L = Hours::LEFT;
    lanes();
    for (int i = 0; i < n; i++) {
        Date d = a + i;
        auto [x, wide] = col(i);
        bool on_ = d == today();
        if (d == win->day && n > 1) { cairo_rectangle(cr, x, 0, wide, 20); rgb(cr, mix(paper, accent_rgb(), .16)); cairo_fill(cr); }
        std::optional<RGB> c = on_ && !dark() ? std::optional<RGB>(accent_rgb()) : on_ ? std::optional<RGB>(RGB{ .55, .75, 1 }) : std::nullopt;
        write(cr, d.text(n == 1 ? "%A, %-d %B" : wide < 110 ? "%a %-d" : "%A %-d"), x, 4, wide, 8.5, on_ || n == 1, c, 1);
    }
    rgb(cr, line);
    for (int i = 0; i < n; i++) { cairo_move_to(cr, col(i).first + .5, 20); cairo_line_to(cr, col(i).first + .5, H); }
    cairo_move_to(cr, 0, 20.5); cairo_line_to(cr, W, 20.5); cairo_move_to(cr, 0, H - .5); cairo_line_to(cr, W, H - .5); cairo_stroke(cr);
    write(cr, "all day", 0, 23, L - 8, 7, false, faint, 2);
    for (auto &p : placed) {
        if (p.lane >= MOST) continue;
        double x = col(p.c).first;
        auto [x2, w2] = col(p.e);
        block(cr, p.o, x + 2, 23 + p.lane * ROW, x2 + w2 - x - 4, ROW - 2, p.o->title(), a + p.c <= p.o->first(), a + p.e >= p.o->last());
    }
}

void Heads::lanes()
{
    auto [a, b] = win->hours->span();
    Vec<int> ends;
    placed.clear();
    Vec<OccP> order;
    for (auto &o : win->occurrences(a, b)) if (Hours::long_one(*o)) order.push_back(o);
    std::stable_sort(order.begin(), order.end(), [](const OccP &x, const OccP &y) {
        if (x->first() != y->first()) return x->first() < y->first();
        int sx = -(x->last() - x->first()), sy = -(y->last() - y->first());
        return sx != sy ? sx < sy : ical::before(x, y);
    });
    for (auto &o : order) {
        int c = std::max(0, o->first() - a), e = std::min(win->hours->n() - 1, o->last() - a);
        size_t k = 0;
        while (k < ends.size() && ends[k] >= c) k++;
        if (k == ends.size()) ends.push_back(0);
        ends[k] = e; placed.push_back({ o, (int)k, c, e });
    }
    gtk_widget_set_size_request(w, -1, 25 + std::max(1, std::min(MOST, (int)ends.size())) * ROW);
}

Date Heads::day_at(double x)
{
    Date a = win->hours->span().first;
    int n = win->hours->n();
    for (int i = 0; i < n; i++) { auto c = col(i); if (x < c.first + c.second) return a + i; }
    return a + (n - 1);
}

void Heads::grab_at(GdkEventButton *e, const Hit *, const OccP &o)
{
    Date d = day_at(e->x);
    if (e->y < 21 && win->kind == "week") { win->go(d); return; }
    win->go(d);
    if (o && editable(*o)) { drag = Drag{}; drag->x = e->x; drag->y = e->y; drag->occ = o; drag->day = d; }
}

void Heads::release()
{
    auto d = drag;
    drag.reset();
    if (d && d->on && d->to) if (int n = *d->to - d->day) win->change(d->occ, d->occ->start + n * DAY, d->occ->end + n * DAY);
}

void Heads::create(double x, double y) { if (y < 21) win->show_day(day_at(x)); else win->new_event(day_at(x)); }

/* ---- the switch ---- */
Switch::Switch(Main *m) : win(m)
{
    w = gtk_drawing_area_new();
    gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(w, 168, 24);
    gtk_widget_add_events(w, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);
    on(w, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); });
    on(w, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { hold((int)std::floor(e->x / 56)); return true; });
    on(w, "button-release-event", [this](GtkWidget *, GdkEventButton *e) {
        auto k = down;
        hold(std::nullopt);
        if (k && *k == (int)std::floor(e->x / 56) && *k >= 0 && *k < 3) win->set_view(VIEWS[*k]);
        return true;
    });
}

void Switch::draw(cairo_t *cr)
{
    rounded(cr, .5, .5, 167, 22, 4);
    cairo_path_t *path = cairo_copy_path(cr);
    cairo_save(cr); cairo_clip(cr);
    static const char *const NAMES[] = { "Day", "Week", "Month" };
    for (int k = 0; k < 3; k++) {
        bool on_ = win->kind == VIEWS[k] || down == k;
        Gradient g(0, 0, 0, 23);
        if (on_) g.stop(0, accent().light).stop(.5, accent().deep).stop(1, accent().glow);
        else if (dark()) g.stop(0, .44, .44, .46).stop(.5, .29, .29, .31).stop(1, .38, .38, .40);
        else g.stop(0, 1, 1, 1).stop(.5, .90, .90, .91).stop(1, .98, .98, .98);
        cairo_rectangle(cr, k * 56, 0, 56, 24); g.use(cr); cairo_fill(cr);
        auto l = own(gtk_widget_create_pango_layout(w, NAMES[k]));
        PangoFontDescription *f = pango_font_description_from_string((Str(FONT) + "9").c_str());
        pango_layout_set_font_description(l, f); pango_font_description_free(f);
        rgb(cr, on_ ? RGB{ .05, .1, .25 } : ink());
        int tw, th;
        pango_layout_get_pixel_size(l, &tw, &th);
        cairo_move_to(cr, k * 56 + (56 - tw) / 2., (23 - th) / 2.); pango_cairo_show_layout(cr, l);
    }
    cairo_restore(cr); cairo_set_line_width(cr, 1); cairo_set_source_rgba(cr, .35, .35, .4, .9);
    for (int k : { 1, 2 }) { cairo_move_to(cr, k * 56 + .5, 1); cairo_line_to(cr, k * 56 + .5, 23); cairo_stroke(cr); }
    cairo_append_path(cr, path); cairo_stroke(cr);
    cairo_path_destroy(path);
}

/* ---- the sheet ---- */
Sheet::Apart Sheet::take_apart(const Str &rule)
{
    Strs parts;
    for (auto &p : split(rule, ";")) if (!p.empty()) parts.push_back(p);
    auto get = [&](const char *k) { for (auto &p : parts) if (upper(p).starts_with(Str(k) + "=")) return partition(p, "=").b; return Str(); };
    Str n = get("COUNT"), u = get("UNTIL");
    std::optional<Date> until;
    if (!u.empty()) try { When t = ical::read_time(u); until = t.is_day ? t.date() : here(t).date(); } catch (const ical::Bad &) {}
    Strs base;
    for (auto &p : parts) { Str up = upper(p); if (!up.starts_with("COUNT=") && !up.starts_with("UNTIL=") && !up.starts_with("WKST=") && up != "INTERVAL=1") base.push_back(p); }
    return { join(";", base), all_digits(n) && !n.empty() ? (int)to_int(n).value_or(0) : 0, until };
}

Sheet::Sheet(Main *m, OccP o, When start, When end) : win(m), occ(o)
{
    d = mk(GTK_TYPE_DIALOG, { { "transient-for", win->w }, { "modal", true }, { "title", o ? "Event" : "New Event" }, { "resizable", false } });
    may = !occ || editable(*occ);
    When s = occ ? occ->start : start, e = occ ? occ->end : end;
    all_day = s.is_day;
    ical::CompP c = occ ? occ->comp : nullptr;
    auto txt = [&](const char *n) { return c ? c->text(n) : Str(); };
    auto entry = [&](const char *n) { GtkWidget *x = mk(GTK_TYPE_ENTRY, { { "activates-default", true }, { "hexpand", true } }); set_entry(x, txt(n)); return x; };
    title = entry("SUMMARY"); place = entry("LOCATION"); link = entry("URL");
    gtk_entry_set_placeholder_text(GTK_ENTRY(title), "New Event");
    whole = gtk_check_button_new_with_label("All day"); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(whole), all_day);
    Date day1 = all_day ? s.date() : here(s).date(), day2 = all_day ? std::max(s, e - DAY).date() : here(e).date();
    d1 = std::make_unique<DateField>(day1, [this](Date a, Date b) { d2->set_day(d2->last + (b - a)); });
    d2 = std::make_unique<DateField>(day2);
    int now_m = std::min(1410, (minutes_of(ical::now()) / 60 + 1) * 60);
    t1 = std::make_unique<TimeField>(all_day ? now_m : minutes_of(s), [this](int a, int b) { follow_time(a, b); });
    t2 = std::make_unique<TimeField>(all_day ? std::min(1439, now_m + 60) : minutes_of(e));
    Pairs cals;
    if (may) { for (auto &x : win->store.calendars) if (x->editable()) cals.push_back({ x->id, x->name }); }
    else cals.push_back({ calstore::calendar_of(*occ)->id, calstore::calendar_of(*occ)->name });
    cal = combo(cals, occ ? calstore::calendar_of(*occ)->id : win->default_calendar()->id);
    ical::CompP master = occ ? occ->res->master() : nullptr;
    rule = master && master->get("RRULE") ? master->get("RRULE")->value : Str();
    Apart apart = take_apart(rule);
    count = apart.count; until = apart.until;
    Pairs rows_ = REPEAT;
    if (std::none_of(REPEAT.begin(), REPEAT.end(), [&](auto &r) { return r.first == apart.base; })) rows_.push_back({ apart.base, "Custom" });
    repeat = combo(rows_, apart.base);
    ends = combo({ { "never", "Never" }, { "count", "After" }, { "until", "On" } }, Str(count ? "count" : until ? "until" : "never"));
    times = gtk_spin_button_new_with_range(1, 999, 1); gtk_spin_button_set_value(GTK_SPIN_BUTTON(times), count ? count : 10);
    stop_day = std::make_unique<DateField>(until ? *until : d1->last + 90);
    Vec<int64_t> al = c ? ical::alarms(*c) : Vec<int64_t>();
    alarm0 = al.empty() ? "-1" : std::to_string(al[0]); many = al.size() > 1;
    if (!occ) alarm0 = all_day ? Str("-1") : std::to_string(conf.whole("calendar", "reminder"));
    alarm = gtk_combo_box_text_new(); fill_alarm();
    notes = mk(GTK_TYPE_TEXT_VIEW, { { "wrap-mode", GTK_WRAP_WORD_CHAR }, { "accepts-tab", false }, { "left-margin", 4 }, { "right-margin", 4 }, { "top-margin", 3 }, { "bottom-margin", 3 } });
    Str described = txt("DESCRIPTION");
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(notes)), described.c_str(), -1);
    GtkWidget *sc = scrolled(notes, { .h = GTK_POLICY_NEVER, .frame = true }); gtk_widget_set_size_request(sc, 320, 74);
    GtkWidget *g = mk(GTK_TYPE_GRID, { { "row-spacing", 8 }, { "column-spacing", 8 }, { "border-width", 18 } }); gtk_widget_set_margin_bottom(g, 0);
    word = label("times");
    tail = hbox({ label("Ends:"), ends, times, word, stop_day->w }, { .spacing = 6 });
    std::pair<const char *, GtkWidget *> rows[] = { { "Title:", title }, { "Location:", place }, { "", whole }, { "From:", hbox({ d1->w, t1->w }) }, { "To:", hbox({ d2->w, t2->w }) }, { "Repeats:", hbox({ repeat }, { .spacing = 10 }) }, { "", tail },
                                                    { "Calendar:", hbox({ cal }) }, { "Reminder:", hbox({ alarm }) }, { "Link:", link }, { "Notes:", sc } };
    int n = 0;
    for (auto &[t, x] : rows) {
        GtkWidget *l = label(t, "", { .x = 1 }); gtk_widget_set_valign(l, x == sc ? GTK_ALIGN_START : GTK_ALIGN_CENTER);
        gtk_grid_attach(GTK_GRID(g), l, 0, n, 1, 1); gtk_grid_attach(GTK_GRID(g), x, 1, n++, 1, 1);
        if (!may) { gtk_widget_set_sensitive(x, x == sc || x == link); gtk_text_view_set_editable(GTK_TEXT_VIEW(notes), false); gtk_editable_set_editable(GTK_EDITABLE(link), false); }
    }
    pack(gtk_dialog_get_content_area(GTK_DIALOG(d)), g, true);
    if (c) {
        Strs names;
        for (auto &p : c->all("ATTENDEE")) names.push_back(!p.first("CN").empty() ? p.first("CN") : split(p.value, ":", 1).back());
        if (!names.empty()) {
            bool cut_ = names.size() > 12;
            if (cut_) names.resize(12);
            GtkWidget *l = label("Invited:", "", { .x = 1 }); gtk_widget_set_valign(l, GTK_ALIGN_START);
            gtk_grid_attach(GTK_GRID(g), l, 0, n, 1, 1); gtk_grid_attach(GTK_GRID(g), label(join(", ", names) + (cut_ ? "…" : ""), "aqua-small", { .wrap = true, .max = 44 }), 1, n, 1, 1);
        }
    }
    if (occ && may) {
        GtkWidget *b = gtk_dialog_add_button(GTK_DIALOG(d), occ->res->repeats() ? "Delete…" : "Delete", 1);
        gtk_button_box_set_child_secondary(GTK_BUTTON_BOX(gtk_widget_get_parent(b)), b, true);
    }
    if (may) gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL);
    GtkWidget *ok = gtk_dialog_add_button(GTK_DIALOG(d), "OK", GTK_RESPONSE_OK); style(ok, "default");
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    gtk_container_set_border_width(GTK_CONTAINER(gtk_widget_get_parent(ok)), 12);
    on(whole, "toggled", [this] { all_day = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(whole)); alarm0 = "-1"; many = false; fill_alarm(); look(); });
    on(repeat, "changed", [this] { look(); });
    on(ends, "changed", [this] { look(); });
    on(d, "response", [this](GtkDialog *, int r) { done(r); });
    on(d, "destroy", [this] { idle([this] { delete this; }); });
    gtk_widget_show_all(d); look(); gtk_widget_grab_focus(title);
}

void Sheet::look()
{
    bool on_ = !chosen_id(repeat).empty();
    Str e = chosen_id(ends);
    show(tail, on_); show(times, e == "count"); show(word, e == "count"); show(stop_day->w, e == "until");
    bool w_ = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(whole));
    show(t1->w, !w_); show(t2->w, !w_);
}

void Sheet::fill_alarm()
{
    Pairs rows = all_day ? REMIND_DAY : REMIND;
    Str a = alarm0;
    if (std::none_of(rows.begin(), rows.end(), [&](auto &r) { return r.first == a; })) rows.push_back({ a, "Custom" });
    if (many) { rows.push_back({ "keep", "Several" }); a = "keep"; }
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(alarm));
    for (auto &[k, t] : rows) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(alarm), k.c_str(), t.c_str());
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(alarm), a.c_str());
}

void Sheet::follow_time(int old, int fresh)
{
    When t = When(d2->last, 0) + (int64_t)0;
    t = When::naive(When(d2->last, 0).us + (int64_t)(t2->last + fresh - old) * MINUTE);
    t2->set_minutes(t.hour() * 60 + t.minute()); d2->set_day(t.date());
}

Str Sheet::rule_now()
{
    Str base = chosen_id(repeat), e = chosen_id(ends);
    int n = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(times));
    Date last = stop_day->day().value_or(stop_day->last);
    Apart was = take_apart(rule);
    if (base == was.base && (e == "count" ? n : 0) == was.count && (e == "until" ? std::optional<Date>(last) : std::nullopt) == was.until) return rule;       // untouched, so exactly as it was
    if (base.empty()) return "";
    if (e == "count") return base + fmt(";COUNT=%d", n);
    if (e == "until") return base + ";UNTIL=" + (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(whole)) ? last.text("%Y%m%d") : at(last, 1439).in(UTC).text("%Y%m%dT%H%M%SZ"));
    return base;
}

void Sheet::done(int r)
{
    if (r == 1) { OccP o = occ; Main *m = win; destroy(); m->delete_one(o); return; }
    if (r != GTK_RESPONSE_OK || !may) { destroy(); return; }
    auto a_ = d1->day(), b_ = d2->day();
    auto m1 = t1->minutes(), m2 = t2->minutes();
    bool w_ = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(whole));
    const char *bad = !a_ || !b_ ? "The date" : !w_ && (!m1 || !m2) ? "The time" : nullptr;
    if (bad) { alert(GTK_WINDOW(d), Str(bad) + " could not be understood.", "Write dates like " + today().text("%x") + " and times like " + clock_of(14 * 60 + 30) + "."); return; }
    When s = w_ ? When(*a_) : at(*a_, *m1), e = w_ ? When(*b_) + DAY : at(*b_, *m2);
    if (e < s || (w_ && e <= s)) { alert(GTK_WINDOW(d), "The event ends before it begins."); return; }
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(notes));
    GtkTextIter from, to;
    gtk_text_buffer_get_bounds(buf, &from, &to);
    Str a = chosen_id(alarm), id = chosen_id(cal);
    Wanted want{ { "SUMMARY", strip(entry_text(title)) }, { "LOCATION", strip(entry_text(place)) }, { "URL", strip(entry_text(link)) }, { "DESCRIPTION", rstrip(take(gtk_text_buffer_get_text(buf, &from, &to, true))) } };
    CalP into;
    for (auto &c : win->store.calendars) if (c->id == id) { into = c; break; }
    if (!into) { destroy(); return; }
    Str rule_ = rule_now();
    bool keep = a == "keep";
    std::optional<int64_t> ring;
    if (!keep && a != "-1") ring = to_int(a);
    gtk_widget_hide(d);
    win->save_event(occ, into, s, e, want, rule_, ring, keep);
    destroy();
}

/* ---- the window ---- */
struct Tick {                                                // a check box in a calendar's colour
    static GtkWidget *make(CalP cal)
    {
        GtkWidget *w = gtk_drawing_area_new();
        gtk_widget_set_valign(w, GTK_ALIGN_CENTER); gtk_widget_set_size_request(w, 15, 15);
        on(w, "draw", [cal](GtkWidget *, cairo_t *cr) {
            RGB c = colour(cal->color);
            rounded(cr, 1.5, 1.5, 12, 12, 3);
            rgb(cr, cal->shown ? c : dark() ? RGB{ .2, .2, .21 } : RGB{ 1, 1, 1 }); cairo_fill_preserve(cr); cairo_set_line_width(cr, 1); rgb(cr, mix(c, { 0, 0, 0 }, .25)); cairo_stroke(cr);
            if (cal->shown) { cairo_set_line_width(cr, 2); cairo_set_source_rgb(cr, 1, 1, 1); cairo_move_to(cr, 4.2, 7.6); cairo_line_to(cr, 6.6, 10.2); cairo_line_to(cr, 11, 4.8); cairo_stroke(cr); }
        });
        return w;
    }
};

Main::Main(Calendar *a) : Window(a, "Calendar", 900, 620), cal_app(a), store(a->store()), day(today())
{
    kind = conf.text("calendar", "view");
    if (kind != "day" && kind != "week" && kind != "month") kind = "month";
    act_text("view", kind, [this](Str v) { set_view(v); });
    act("new", [this] { act_new(); }); act("new-calendar", [this] { card("New calendar on this computer"); });
    act("subscribe", [this] { act_subscribe(); }); act("add-account", [this] { act_add_account(); });
    act("import", [this] { files_dialog(this, { .title = "Import", .filters = ICS }, [this](Strs p) { cal_app->open_items(p); }); });
    act("export", [this] { act_export(); });
    act("undo", [this] { swap(undone, redone, true); }); act("redo", [this] { swap(redone, undone, false); });
    act("delete", [this] { act_delete(); }); act("info", [this] { act_info(); }); act("find", [this] { act_find(); });
    act("today", [this] { act_today(); }); act("next", [this] { turn(1); }); act("previous", [this] { turn(-1); });
    act("go-to", [this] { act_go_to(); }); act("refresh", [this] { cal_app->sync(); }); act("sidebar", [this] { act_sidebar(); });
    act("toggle-toolbar", [this] { toggle_toolbar(); });
    act("calendar", [this] { if (selected) card("Calendar “" + selected->name + "”", selected); });
    act("only", [this] { act_only(); }); act("remove-calendar", [this] { act_remove_calendar(); });
    act("password", [this] { act_password(); }); act("remove-account", [this] { act_remove_account(); });
    act("new-here", [this] { act_new_here(); }); act("paste-here", [this] { act_paste_here(); });

    Toolbar *t = add_toolbar(); gtk_widget_set_name(t->w, "calendar-bar");
    t->add(hbox({ button("◀", [this] { turn(-1); }), button("Today", [this] { act_today(); }), button("▶", [this] { turn(1); }) }, { .spacing = 0 }), "Go");
    sw = new Switch(this); t->add(sw->w, "View");
    when_label = label("", "aqua-strong", { .x = .5 }); t->space(); t->add(when_label); t->space();
    search = mk(GTK_TYPE_SEARCH_ENTRY, { { "width-chars", 14 } });
    on(search, "search-changed", [this] { look_for(); }); on(search, "stop-search", [this] { set_entry(search, ""); }); on(search, "activate", [this] { to_found(); });
    t->add(search, "Search");
    list = mk(GTK_TYPE_LIST_BOX, { { "selection-mode", GTK_SELECTION_BROWSE }, { "activate-on-single-click", false } });
    style(list, "sidebar");
    on(list, "row-selected", [this](GtkListBox *, GtkListBoxRow *r) { if (Row *x = row_of(r)) selected = x->cal; });
    on(list, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return list_press(e); });
    on(list, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return list_key(e); });
    small = new Small(day, [this](Date d) { go(d); }, [this](Date a_, Date b_) { return busy_days(a_, b_); });
    margins(small->w, 6, 6, 6, 4);
    GtkWidget *plus = gtk_button_new_with_label("+");
    on(plus, "clicked", [plus] { popup(plus, adding()); }); gtk_widget_set_tooltip_text(plus, "Add a calendar or an account");
    side = vbox({ X(scrolled(list, { .h = GTK_POLICY_NEVER })), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), small->w, hbox({ plus, nullptr }, { .margin = 4 }) }, { .spacing = 0 });
    gtk_widget_set_size_request(side, 186, -1);
    month = new Month(this); heads = new Heads(this); hours = new Hours(this); scroll = scrolled(hours->w, { .h = GTK_POLICY_NEVER });
    on(month->w, "scroll-event", [this](GtkWidget *, GdkEventScroll *e) { return wheel(e); });
    found = own(gtk_list_store_new(4, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT));
    table = gtk_tree_view_new_with_model(GTK_TREE_MODEL(found.p));
    on(table, "row-activated", [this](GtkTreeView *, GtkTreePath *p) { int i = gtk_tree_path_get_indices(p)[0]; if (i < (int)hits.size()) show_found(hits[i]); });
    const char *const HEADS[] = { "When", "Event", "Calendar" };
    for (int n = 0; n < 3; n++) {
        auto *r = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_TEXT, { { "ellipsize", PANGO_ELLIPSIZE_END } });
        GtkTreeViewColumn *c = gtk_tree_view_column_new_with_attributes(HEADS[n], r, "text", n, nullptr);
        gtk_tree_view_column_set_expand(c, n == 1); gtk_tree_view_column_set_resizable(c, true); gtk_tree_view_column_set_min_width(c, n == 0 ? 210 : n == 1 ? 160 : 100);
        gtk_tree_view_append_column(GTK_TREE_VIEW(table), c);
    }
    stack = gtk_stack_new();
    gtk_stack_add_named(GTK_STACK(stack), month->w, "month");
    gtk_stack_add_named(GTK_STACK(stack), vbox({ heads->w, X(scroll) }, { .spacing = 0 }), "hours");
    gtk_stack_add_named(GTK_STACK(stack), scrolled(table), "found");
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    pack(body, side);
    rule_line = gtk_separator_new(GTK_ORIENTATION_VERTICAL); pack(body, rule_line); pack(body, stack, true);
    note = label("", "aqua-small", { .ellipsize = PANGO_ELLIPSIZE_END });
    more = button("Details…", [this] { details(); }); spin = gtk_spinner_new();
    foot = hbox({ spin, X(note), more }, { .spacing = 6 }); margins(foot, 8, 20, 2, 2);
    pack(box, body, true); pack(box, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL)); pack(box, foot);
    gtk_drag_dest_set(widget(), GTK_DEST_DEFAULT_ALL, nullptr, 0, GDK_ACTION_COPY); gtk_drag_dest_add_uri_targets(widget());
    on(w, "drag-data-received", [this](GtkWidget *, GdkDragContext *, int, int, GtkSelectionData *data) {
        Strs paths;
        char **uris = gtk_selection_data_get_uris(data);
        for (int i = 0; uris && uris[i]; i++) if (Str p = path_of_uri(uris[i]); !p.empty()) paths.push_back(p);
        g_strfreev(uris);
        if (!paths.empty()) cal_app->open_items(paths);
    });
    listener = [this] { refresh(); };
    store.listeners.push_back(&listener);
    watching = conf.watch([this] { refresh(); });
    tick_id = after_s(30, [this] { minute(); return true; });
    seen = today();
    gtk_widget_show_all(overlay); show(side, conf.flag("calendar", "sidebar")); refresh(); set_view(kind);
    gtk_widget_show(widget()); gtk_widget_grab_focus(canvas()->w);
    idle([me = Keep<Main>(this)] { if (!me->gone) me->to_hours(); });
}

Main::~Main() { delete sw; delete month; delete heads; delete hours; }

void Main::destroyed()
{
    std::erase(store.listeners, &listener); conf.unwatch(watching); ::stop(tick_id);
    cal_app->window = nullptr; store.flush();
}

void Main::minute()
{
    if (today() != seen) { if (day == seen) day = today(); seen = today(); refresh(); }
    else if (kind != "month") hours->queue();
}

std::set<int> Main::busy_days(Date a, Date b)
{
    std::set<int> v;
    for (auto &o : occurrences(a, b)) for (int n = 0; n < std::min(60, o->last() - o->first() + 1); n++) v.insert(o->first().o + n);
    return v;
}

void Main::refresh()
{
    if (chosen) {
        auto [a, b] = span();
        OccP next;
        for (auto &o : occurrences(a, b)) if (o->key() == chosen->key()) { next = o; break; }
        chosen = next;
    }
    fill_list(); redraw();
    auto &s = store;
    show(spin, s.busy);
    if (s.busy) gtk_spinner_start(GTK_SPINNER(spin)); else gtk_spinner_stop(GTK_SPINNER(spin));
    size_t n = s.problems.size();
    show(more, n && !s.busy);
    int waiting = 0;
    for (auto &c : s.calendars) for (auto &[k, i] : c->items.dict) if (!i["state"].text().empty()) waiting++;
    Str text = s.busy ? "Bringing the calendars up to date…" : n ? s.problems[0].text : cal_app->synced && !waiting ? "Up to date at " + clock_text(*cal_app->synced)
             : waiting ? fmt("%d %s to be sent to the server", waiting, waiting == 1 ? "change waits" : "changes wait") : Str();
    set_label(note, text);
    show(foot, !text.empty());
    if (!strip(entry_text(search)).empty()) look_for();
}

void Main::redraw()
{
    Date d = day;
    auto [a, b] = span();
    b = b - 1;
    set_label(when_label, kind == "month" ? d.text("%B %Y") : kind == "day" ? d.text("%-d %B %Y")
        : a.text(a.month() == b.month() ? "%-d" : a.year() == b.year() ? "%-d %b" : "%-d %b %Y") + " – " + b.text(a.month() == b.month() ? "%-d %B %Y" : "%-d %b %Y"));
    small->show_day(d);
    if (kind != "month") heads->lanes();
    month->queue(); heads->queue(); hours->queue(); gtk_widget_queue_draw(sw->w);
    can();
}

void Main::can()
{
    bool on_ = (bool)chosen, may = on_ && editable(*chosen);
    enable("info", on_); enable("delete", may); enable("undo", !undone.empty()); enable("redo", !redone.empty());
}

void Main::turn(int n)
{
    chosen = nullptr;
    if (kind == "month") {
        int m = day.year() * 12 + day.month() - 1 + n;
        Date first(m / 12, m % 12 + 1, 1);
        go(std::min(first + (day.day() - 1), (first + 31).with_day(1) - 1));
    } else go(day + n * (kind == "week" ? 7 : 1));
}

bool Main::wheel(GdkEventScroll *e)
{
    double dx, dy;
    bool ok = gdk_event_get_scroll_deltas((GdkEvent *)e, &dx, &dy);
    wheeled += ok ? dy : e->direction == GDK_SCROLL_UP ? -1 : e->direction == GDK_SCROLL_DOWN ? 1 : 0;
    if (std::fabs(wheeled) >= 1) { turn(wheeled > 0 ? 1 : -1); wheeled = 0; }
    return true;
}

void Main::next_event(int n)
{
    auto [a, b] = span();
    Vec<OccP> all = occurrences(a, b);
    if (all.empty()) return;
    int size = (int)all.size(), k = -1;
    for (int i = 0; i < size && k < 0; i++) if (is_chosen(*all[i])) k = i;
    if (k < 0) {
        k = 0;
        for (int i = 0; i < size; i++) if (all[i]->last() >= day) { k = i; break; }
        k -= n > 0;
    }
    OccP o = all[((k + n) % size + size) % size];
    day = std::max(a, o->first()); choose(o); reveal(*o);
}

void Main::reveal(const Occ &o)
{
    if (kind == "month" || Hours::long_one(o)) return;
    double y = minutes_of(o.start) * hours->hour / 60.;
    gtk_adjustment_clamp_page(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll)), y - 60, y + 160);
}

void Main::to_hours()
{
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
    When now = ical::now();
    auto [a, b] = hours->span();
    int y = conf.whole("calendar", "day_start");
    if (a <= now.date() && now.date() < b && now.hour() > y + 7) y = now.hour() - 5;
    gtk_adjustment_set_value(adj, y * hours->hour - 6);
}

void Main::set_view(const Str &k)
{
    bool first = kind != k && k != "month" && kind == "month";
    kind = k; set_state("view", View(k));
    if (conf.text("calendar", "view") != k) conf.set("calendar", "view", k);
    if (!entry_text(search).empty()) set_entry(search, "");
    gtk_stack_set_visible_child_name(GTK_STACK(stack), k == "month" ? "month" : "hours"); redraw(); gtk_widget_grab_focus(canvas()->w);
    if (first) idle([me = Keep<Main>(this)] { if (!me->gone) me->to_hours(); });
}

void Main::act_sidebar()
{
    bool on_ = !gtk_widget_get_visible(side);
    show(side, on_); show(rule_line, on_); conf.set("calendar", "sidebar", on_);
}

void Main::act_find()
{
    if (!gtk_widget_get_visible(toolbar->w)) toggle_toolbar();
    gtk_widget_grab_focus(search);
}

void Main::act_go_to()
{
    ask_text(this, "Go to which day?", { .value = day.text("%x"), .ok = "Go" }, [this](Str t) {
        if (auto d = read_date(t)) go(*d); else alert(this, "“" + t + "” is not a date.");
    });
}

void Main::look_for()
{
    Str q = fold(strip(entry_text(search)));
    if (q.empty()) { gtk_stack_set_visible_child_name(GTK_STACK(stack), kind == "month" ? "month" : "hours"); return; }
    Date now = today();
    gtk_list_store_clear(found); hits.clear();
    Vec<OccP> all;
    for (auto &o : occurrences(now - 730, now + 730)) {
        Str text = fold(join(" ", { o->comp->text("SUMMARY"), o->comp->text("LOCATION"), o->comp->text("DESCRIPTION") }));
        bool every = true;
        for (auto &word : words_of(q)) every &= has(text, word);
        if (every) all.push_back(o);
    }
    std::stable_sort(all.begin(), all.end(), [&](const OccP &a, const OccP &b) {           // what is still to come first
        bool pa = a->last() < now, pb = b->last() < now;
        if (pa != pb) return pb;
        return std::abs(a->first() - now) < std::abs(b->first() - now);
    });
    if (all.size() > 300) all.resize(300);
    hits = all;
    for (auto &o : hits) gtk_list_store_insert_with_values(found, nullptr, -1, 0, when_words(*o).c_str(), 1, o->title().c_str(), 2, calstore::calendar_of(*o)->name.c_str(), -1);
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "found");
}

void Main::to_found()
{
    if (!hits.empty() && !strip(entry_text(search)).empty()) {
        gtk_widget_grab_focus(table);
        GtkTreePath *p = gtk_tree_path_new_from_indices(0, -1);
        gtk_tree_view_set_cursor(GTK_TREE_VIEW(table), p, nullptr, false);
        gtk_tree_path_free(p);
    }
}

void Main::show_found(OccP o) { set_entry(search, ""); chosen = o; go(o->first()); reveal(*o); gtk_widget_grab_focus(canvas()->w); }

void Main::fill_list()
{
    auto &s = store;
    Str k;
    for (auto &c : s.calendars) k += join("\1", { c->id, c->name, c->color, c->shown ? "1" : "0", c->account, c->readonly ? "1" : "0" }) + "\2";
    for (auto &a : s.accounts) k += (*a)["id"].text() + "\1" + (*a)["name"].text() + "\2";
    k += dark() ? "d" : "l";
    for (auto &p : s.problems) k += fmt("%p%p", p.account.get(), p.calendar.get());
    if (listed == k) return;
    listed = k;
    CalP keep = selected;
    for (auto *r : children(list)) gtk_widget_destroy(r);
    auto bad_cal = [&](const CalP &c) { return std::any_of(s.problems.begin(), s.problems.end(), [&](auto &p) { return p.calendar == c; }); };
    auto bad_acc = [&](const calstore::Account &a) { return std::any_of(s.problems.begin(), s.problems.end(), [&](auto &p) { return p.account == a; }); };
    struct Group { Str name; calstore::Account acc; Vec<CalP> cals; };
    Vec<Group> groups{ { "On This Computer", nullptr, {} } };
    for (auto &c : s.calendars) if (c->kind == calstore::LOCAL) groups[0].cals.push_back(c);
    for (auto &a : s.accounts) {
        Group g{ (*a)["name"].text(), a, {} };
        for (auto &c : s.calendars) if (c->account == (*a)["id"].text()) g.cals.push_back(c);
        groups.push_back(g);
    }
    Group feeds{ "Subscriptions", nullptr, {} };
    for (auto &c : s.calendars) if (c->kind == calstore::FEED) feeds.cals.push_back(c);
    groups.push_back(feeds);
    auto attach = [&](GtkWidget *r, Row what) {
        g_object_set_data_full(G_OBJECT(r), "what", new Row(what), [](gpointer p) { delete (Row *)p; });
        gtk_container_add(GTK_CONTAINER(list), r);
    };
    for (auto &g : groups) {
        if (g.cals.empty() && !g.acc) continue;
        GtkWidget *r = mk(GTK_TYPE_LIST_BOX_ROW, { { "selectable", false }, { "activatable", false } });
        GtkWidget *l = label(g.name, "aqua-small aqua-strong", { .ellipsize = PANGO_ELLIPSIZE_END }); margins(l, 5, 5, 5, 5);
        Kids kids{ X(l) };
        if (g.acc && bad_acc(g.acc)) { GtkWidget *x = label("⚠"); gtk_widget_set_margin_end(x, 8); gtk_widget_set_tooltip_text(x, "There is trouble with this account"); kids.push_back(x); }
        gtk_container_add(GTK_CONTAINER(r), hbox(kids)); attach(r, { nullptr, g.acc });
        for (auto &c : g.cals) {
            GtkWidget *row = gtk_list_box_row_new();
            GtkWidget *name_ = label(c->name, "", { .ellipsize = PANGO_ELLIPSIZE_END });
            Kids in{ Tick::make(c), X(name_) };
            if (bad_cal(c)) in.push_back(label("⚠"));
            GtkWidget *h = hbox(in, { .spacing = 7 }); margins(h, 12, 6, 2, 2);
            gtk_container_add(GTK_CONTAINER(row), h); attach(row, { c, g.acc });
            gtk_widget_set_tooltip_text(row, (c->name + (c->editable() ? "" : " (read only)")).c_str());
            if (c == keep) gtk_list_box_select_row(GTK_LIST_BOX(list), GTK_LIST_BOX_ROW(row));
        }
    }
    gtk_widget_show_all(list);
}

CalP Main::default_calendar()
{
    Vec<CalP> ok;
    for (auto &c : store.calendars) if (c->editable()) ok.push_back(c);
    if (std::find(ok.begin(), ok.end(), selected) != ok.end()) return selected;
    Str last = conf.text("calendar", "last");
    for (auto &c : ok) if (c->id == last) return c;
    return ok.empty() ? nullptr : ok[0];
}

bool Main::list_key(GdkEventKey *e)
{
    if (e->keyval != GDK_KEY_space || !selected) return false;
    toggle(selected);
    return true;
}

bool Main::list_press(GdkEventButton *e)
{
    GtkListBoxRow *r = gtk_list_box_get_row_at_y(GTK_LIST_BOX(list), (int)e->y);
    Row *x = row_of(r);
    if (!x) { if (e->button != 3) return false; popup(list, adding(), e); return true; }
    CalP c = x->cal;
    if (e->button == 1 && c) {
        if (e->x < 32) { toggle(c); return true; }
        if (e->type == GDK_2BUTTON_PRESS) { gtk_list_box_select_row(GTK_LIST_BOX(list), r); card("Calendar “" + c->name + "”", c); return true; }
    }
    if (e->button == 3) {
        if (c) {
            gtk_list_box_select_row(GTK_LIST_BOX(list), r);
            popup(list, { { "Get Info…", "win.calendar" }, { "Show Only This", "win.only" }, nullptr, { "Export…", "win.export" }, nullptr, { "Delete…", "win.remove-calendar" } }, e);
        } else if (x->acc) {
            acc = x->acc;
            popup(list, { { "Change Password…", "win.password" }, nullptr, { "Remove Account…", "win.remove-account" } }, e);
        }
        return true;
    }
    return false;
}

void Main::act_only()
{
    for (auto &c : store.calendars) c->shown = c == selected;
    store.changed();
}

void Main::card(const Str &title_, CalP cal)                // name and colour of a calendar
{
    GtkWidget *n = mk(GTK_TYPE_ENTRY, { { "activates-default", true }, { "sensitive", !cal || cal->kind != calstore::DAV } });
    if (cal) set_entry(n, cal->name);
    GtkWidget *c = gtk_color_button_new();
    gtk_color_button_set_title(GTK_COLOR_BUTTON(c), "Color");
    Str start = cal ? cal->color : Str();
    if (!cal) {
        start = calstore::COLORS[0];
        for (auto &x : calstore::COLORS) if (std::none_of(store.calendars.begin(), store.calendars.end(), [&](const CalP &y) { return y->color == x; })) { start = x; break; }
    }
    GdkRGBA k;
    if (gdk_rgba_parse(&k, start.c_str())) gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(c), &k);
    Str detail = !cal ? "" : cal->kind == calstore::DAV ? "The name comes from the server. The color is only used here." : cal->kind == calstore::FEED ? cal->url : "";
    alert(this, title_, detail, { .buttons = { "Cancel", "OK" }, .icon = "calendar", .extra = hbox({ label("Name:"), X(n), c }) }, [this, n = Ref<GtkWidget>(n), c = Ref<GtkWidget>(c), cal](Str b) {
        if (b != "OK") return;
        GdkRGBA r;
        gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(c.p), &r);
        Str color = fmt("#%02x%02x%02x", (int)nearest(r.red * 255), (int)nearest(r.green * 255), (int)nearest(r.blue * 255)), name_ = strip(entry_text(n));
        if (name_.empty()) name_ = "Untitled";
        if (cal) { cal->name = name_; cal->color = color; store.changed(); }
        else { selected = store.add(Json::object({ { "name", name_ }, { "color", color } })); listed.reset(); refresh(); }
    });
    gtk_widget_grab_focus(n);
}

void Main::act_remove_calendar()
{
    CalP c = selected;
    if (!c) return;
    if (c->kind == calstore::DAV) {
        alert(this, "Remove “" + c->name + "” from this computer?", "It stays on the server and on your other devices. Remove the account and add it again to get it back.", { .buttons = { "Cancel", "Remove" } }, [this, c](Str b) {
            if (b != "Remove") return;
            if (auto a = store.account(c->account)) {
                Json ignored = (*a)["ignored"].kind == Json::LIST ? (*a)["ignored"] : Json::array();
                ignored.list.emplace_back(c->url); a->set("ignored", ignored);
            }
            selected = nullptr; store.remove(c);
        });
        return;
    }
    alert(this, "Delete the calendar “" + c->name + "”?", c->kind == calstore::FEED ? Str("It can be subscribed to again.") : fmt("Its %d events are deleted with it. You can’t undo this.", (int)c->res.size()), { .buttons = { "Cancel", "Delete" } }, [this, c](Str b) {
        if (b == "Delete") { selected = nullptr; forget(c.get()); store.remove(c); }
    });
}

void Main::forget(const calstore::Calendar *c)
{
    for (auto *x : { &undone, &redone }) std::erase_if(*x, [&](const Undone &u) { return u.cal.get() == c || u.old.get() == c; });
}

void Main::act_export()
{
    CalP c = selected ? selected : default_calendar();
    if (!c) return;
    file_dialog(this, { .save = true, .title = "Export “" + c->name + "”", .name = swap_all(c->name, "/", "-") + ".ics" }, [this, c](Str p) {
        try { calstore::write(p, store.export_text(*c)); } catch (const Trouble &e) { alert(this, "The calendar could not be exported.", e.what()); }
    });
}

/* ---- servers ---- */
void Main::act_add_account()
{
    Pairs kinds;
    for (size_t n = 0; n < SERVERS.size(); n++) kinds.push_back({ std::to_string(n), SERVERS[n].first });
    GtkWidget *k = combo(kinds, Str("0"));
    auto entry = [] { return mk(GTK_TYPE_ENTRY, { { "activates-default", true }, { "hexpand", true }, { "width-chars", 34 } }); };
    GtkWidget *u = entry(), *n = entry(), *p = entry();
    gtk_entry_set_visibility(GTK_ENTRY(p), false); gtk_entry_set_placeholder_text(GTK_ENTRY(u), "https://");
    on(k, "changed", [k, u] { set_entry(u, SERVERS[(size_t)to_int(chosen_id(k)).value_or(0)].second); });
    GtkWidget *g = mk(GTK_TYPE_GRID, { { "row-spacing", 8 }, { "column-spacing", 8 } });
    int i = 0;
    for (auto &[t, x] : { std::pair<const char *, GtkWidget *>{ "Service:", k }, { "Server:", u }, { "User name:", n }, { "Password:", p } }) { gtk_grid_attach(GTK_GRID(g), label(t, "", { .x = 1 }), 0, i, 1, 1); gtk_grid_attach(GTK_GRID(g), x, 1, i++, 1, 1); }
    alert(this, "Add an account on a calendar server", "Cheetah speaks CalDAV, as most servers do. iCloud and Fastmail want a password made for this program, not your usual one. For a Google calendar, use Subscribe with its secret iCal address.",
          { .buttons = { "Cancel", "Add" }, .icon = "calendar", .extra = g }, [this, u = Ref<GtkWidget>(u), n = Ref<GtkWidget>(n), p = Ref<GtkWidget>(p)](Str b) { if (b == "Add") try_account(strip(entry_text(u)), strip(entry_text(n)), entry_text(p)); });
    gtk_widget_grab_focus(u);
}

void Main::try_account(const Str &given, const Str &user, const Str &pw, bool sure)
{
    Str url;
    try { url = caldav::tidy(given); } catch (const caldav::Failure &e) { alert(this, e.what()); return; }
    Str host = caldav::split_url(url).host;
    if (url.starts_with("http:") && !caldav::is_local(host) && !sure) {
        alert(this, "The connection to “" + host + "” is not encrypted.", "Anyone on the way could read your password and your calendars.", { .buttons = { "Cancel", "Connect Anyway" }, .def = "Cancel" },
              [this, url, user, pw](Str b) { if (b != "Cancel") try_account(url, user, pw, true); });
        return;
    }
    auto a = std::make_shared<Json>(Json::object({ { "id", take(g_uuid_string_random()).substr(0, 12) }, { "name", host }, { "url", url }, { "user", user } }));
    for (auto &x : store.accounts) if ((*x)["url"].text() == url && (*x)["user"].text() == user) { alert(this, "This account is there already."); return; }
    set_label(note, "Looking for calendars at " + host + "…"); show(foot); show(spin); gtk_spinner_start(GTK_SPINNER(spin));
    thread([me = Keep<Main>(this), a, url, user, pw, copy = *a] {
        size_t got = 0;
        Str bad;
        try { caldav::Client c(url, user, pw); got = c.calendars().size(); } catch (const Trouble &e) { bad = e.what(); }
        bool kept = got && calstore::set_password(copy, pw);
        idle_([me, a, got, bad, kept] { if (!me->gone) me->tried(a, got, bad, kept); return false; });
    });
}

void Main::tried(calstore::Account a, size_t got, const Str &bad, bool kept)
{
    refresh();
    if (!got) { alert(this, !bad.empty() ? "No calendars could be added." : "There are no calendars in this account.", bad); return; }
    store.accounts.push_back(a); store.changed(); cal_app->sync();
    if (!kept) alert(this, "The password could not be stored safely.", "There is no keyring on this computer, so Calendar will ask for the password again after it was closed.");
}

void Main::act_subscribe(const Str &url)
{
    ask_text(this, "Subscribe to a published calendar", { .value = url, .ok = "Subscribe", .detail = "Its address usually begins with webcal:// or ends in .ics. You will see its events, but can’t change them." }, [this](Str u) { subscribe(u); });
}

void Main::subscribe(const Str &given)
{
    Str url;
    try { url = caldav::tidy(given); } catch (const caldav::Failure &e) { alert(this, e.what()); return; }
    for (auto &c : store.calendars) if (c->url == url) { alert(this, "You have subscribed to this calendar already."); return; }
    thread([me = Keep<Main>(this), url] {
        Str bad, name_;
        try {
            caldav::Client c(url);
            auto got = c.download();
            auto cals = ical::parse(got ? got->first : Str());
            name_ = cals[0]->text("X-WR-CALNAME");
        } catch (const ical::Bad &) { bad = "There is no calendar at that address."; }
        catch (const Trouble &e) { bad = e.what(); }
        idle_([me, url, bad, name_] {
            if (me->gone) return false;
            if (!bad.empty()) { alert(me.p, "The calendar could not be subscribed to.", bad); return false; }
            Str n = name_;
            if (n.empty()) { n = base_name(caldav::split_url(url).path); if (n.ends_with(".ics")) n.resize(n.size() - 4); }
            if (n.empty()) n = "Subscription";
            me->store.add(Json::object({ { "kind", calstore::FEED }, { "url", url }, { "name", n } })); me->cal_app->sync();
            return false;
        });
    });
}

void Main::act_password()
{
    calstore::Account a = acc;
    if (!a) return;
    ask_text(this, "Password for " + (*a)["user"].text() + " at “" + (*a)["name"].text() + "”", { .value = "", .ok = "OK", .secret = true }, [app_ = cal_app, copy = *a](Str p) {
        thread([app_, copy, p] { calstore::set_password(copy, p); idle_([app_] { app_->sync(); return false; }); });
    });
}

void Main::act_remove_account()
{
    calstore::Account a = acc;
    if (!a) return;
    int wait = 0;
    for (auto &c : store.calendars) if (c->account == (*a)["id"].text()) for (auto &[k, i] : c->items.dict) if (!i["state"].text().empty()) wait++;
    alert(this, "Remove the account “" + (*a)["name"].text() + "”?", "Its calendars stay on the server." + (wait ? fmt(" But %d changes made here have not been sent yet and would be lost.", wait) : Str()), { .buttons = { "Cancel", "Remove" } }, [this, a](Str b) {
        if (b != "Remove") return;
        for (auto &c : store.calendars) if (c->account == (*a)["id"].text()) forget(c.get());
        selected = nullptr; store.remove_account(a);
    });
}

void Main::details()
{
    calstore::Account denied;
    Strs lines;
    for (auto &p : store.problems) { if (p.denied && !denied) denied = p.account; lines.push_back(p.name + ": " + p.text); }
    Strs buttons;
    if (denied) buttons.push_back("Password…");
    buttons.push_back("Try Again"); buttons.push_back("OK");
    alert(this, "Not everything could be brought up to date.", join("\n\n", lines), { .buttons = buttons }, [this, denied](Str b) {
        if (b == "Password…") { acc = denied; act_password(); }
        else if (b == "Try Again") cal_app->sync();
    });
}

/* ---- events ---- */
bool Main::context(Canvas *c, OccP o, std::pair<Date, std::optional<int>> moment, GdkEventButton *e)
{
    choose(o); spot = moment;
    if (o) popup(c->w, { { "Get Info", "win.info" }, nullptr, { "Cut", "win.cut" }, { "Copy", "win.copy" }, nullptr, { "Delete", "win.delete" } }, e);
    else popup(c->w, { { "New Event…", "win.new-here" }, { "Paste", "win.paste-here" } }, e);
    return true;
}

void Main::act_new_here()
{
    auto [d, m] = spot;
    if (m) new_event(at(d, *m), at(d, *m + 60)); else new_event(When(d));
}

void Main::act_new()
{
    int m = day == today() ? std::min(1380, (minutes_of(ical::now()) / 60 + 1) * 60) : std::min(1380, std::max(9, conf.whole("calendar", "day_start")) * 60);
    new_event(at(day, m), at(day, m + 60));
}

void Main::new_event(When start, std::optional<When> end)
{
    if (!default_calendar()) { alert(this, "There is no calendar you can write in.", "Make one with File › New Calendar."); return; }
    if (start.is_day && !end && kind == "month") {
        int m = std::max(9, conf.whole("calendar", "day_start")) * 60;
        Date d = start.date();
        start = at(d, m); end = at(d, m + 60);
    }
    new Sheet(this, nullptr, start, end ? *end : start + DAY);
}

void Main::act_delete()
{
    GtkWidget *f = gtk_window_get_focus(w);
    if (f && GTK_IS_EDITABLE(f)) gtk_editable_delete_selection(GTK_EDITABLE(f));
    else if (chosen && editable(*chosen)) delete_one(chosen);
}

void Main::act_copy()
{
    if (!chosen || in_text()) { Window::act_copy(); return; }
    clip = chosen; copy_text(clip->title() + "\n" + when_words(*clip));
}

void Main::act_cut()
{
    if (!chosen || in_text()) { Window::act_cut(); return; }
    act_copy();
    if (editable(*chosen)) delete_one(chosen);
}

void Main::act_paste()
{
    if (in_text()) { Window::act_paste(); return; }
    OccP o = clip;
    CalP cal = default_calendar();
    if (!o || !cal) return;
    int64_t n = (int64_t)(day - o->first()) * DAY;
    ical::ResP r = ical::new_event(o->title(), o->start + n, o->end + n);
    ical::CompP e = r->master();
    for (auto &p : o->comp->props) if (p.name == "LOCATION" || p.name == "DESCRIPTION" || p.name == "URL") e->props.push_back(p);
    e->kids.clear();
    for (auto &k : o->comp->sub("VALARM")) e->kids.push_back(k->copy());
    put(cal, r);
}

/* Store a version of an event and remember the one before for Undo. */
void Main::put(const CalP &cal, const ical::ResP &res, const ical::ResP &before, const CalP &old)
{
    undone.push_back({ cal, res->uid, before ? std::optional<Str>(before->write()) : std::nullopt, old ? old : cal, res->write() });
    redone.clear();
    if (undone.size() > 100) undone.erase(undone.begin(), undone.end() - 100);
    if (old && old != cal) store.del(old, before);
    store.put(cal, res);
    if (conf.text("calendar", "last") != cal->id) conf.set("calendar", "last", cal->id);
}

void Main::swap(Vec<Undone> &a, Vec<Undone> &b, bool back)
{
    if (a.empty()) return;
    Undone u = a.back();
    a.pop_back(); b.push_back(u);
    std::optional<Str> text = back ? u.before : u.after;
    CalP to = back ? u.old : u.cal, from = back ? u.cal : u.old;
    ical::ResP r;
    for (auto &[n, x] : from->res) if (x->uid == u.uid) { r = x; break; }
    if (r && (!text || to != from)) store.del(from, r);
    if (text) try { store.put(to, std::make_shared<ical::Resource>(ical::parse(*text)[0])); } catch (const ical::Bad &) {}
    can();
}

bool Main::fresh(const Occ &o)                              // the event as it is now, if a server has not replaced it since
{
    for (auto &[n, r] : calstore::calendar_of(o)->res) if (r == o.res) return true;
    return false;
}

OccP Main::twin(const Occ &o)                               // a copy of an event to change, and the same appearance in it
{
    ical::ResP r = o.res->copy();
    auto t = std::make_shared<Occ>(o);
    t->res = r;
    for (size_t n = 0; n < o.res->cal->kids.size(); n++) if (o.res->cal->kids[n] == o.comp) t->comp = r->cal->kids[n];
    return t;
}

static CalP shared_of(const Occ &o) { return std::static_pointer_cast<calstore::Calendar>(o.held); }
static OccP made(const ical::ResP &r, const ical::CompP &c, const When &s, const When &e, const When &rid, const CalP &cal)
{
    auto o = std::make_shared<Occ>();
    o->res = r; o->comp = c; o->start = s; o->end = e; o->rid = rid; o->calendar = cal.get(); o->held = cal;
    return o;
}

/* Ask whether one appearance is meant or all of them: done("one" | "later" | "all"). */
void Main::which(const OccP &o, const char *what, std::function<void(Str)> done, bool later)
{
    if (!o->res->repeats()) { done("all"); return; }
    Strs buttons{ "Cancel", "Only This One" };
    if (later) buttons.push_back("This and Later Ones");
    buttons.push_back("All");
    alert(this, "“" + o->title() + "” repeats.", what, { .buttons = buttons, .def = "Only This One" }, [done](Str b) {
        if (b == "Only This One") done("one"); else if (b == "This and Later Ones") done("later"); else if (b == "All") done("all");
    });
}

void Main::change(const OccP &o, When start, When end)      // new times after dragging
{
    if (!o->all_day()) { start = start.in(o->start.zone); end = end.in(o->start.zone); }
    which(o, "Do you want to move only this one, or all of them?", [this, o, start, end](Str how) {
        if (!fresh(*o)) { alert(this, "“" + o->title() + "” has just been changed on the server.", "Please try again."); return; }
        OccP t = twin(*o);
        ical::ResP r = t->res;
        ical::CompP c = t->comp;
        if (how == "one") { c = r->override_(*t); r->set_span(*c, start, end); ical::Resource::touch(*c); }
        else if (t->comp != r->master() && !r->repeats()) { r->set_span(*t->comp, start, end); ical::Resource::touch(*t->comp); }
        else { r->move_all(*t, start, end); ical::Resource::touch(*r->master()); }
        CalP cal = shared_of(*o);
        put(cal, r, o->res);
        chosen = made(r, t->comp, start, end, how == "one" ? o->rid : start, cal); refresh();
    });
}

void Main::delete_one(const OccP &o)
{
    which(o, "Do you want to delete only this one, or others too?", [this, o](Str how) {
        CalP cal = shared_of(*o);
        if (how == "all") {
            undone.push_back({ cal, o->res->uid, o->res->write(), cal, std::nullopt }); redone.clear(); chosen = nullptr; store.del(cal, o->res);
            return;
        }
        OccP t = twin(*o);
        if (how == "one") t->res->exclude(*t); else t->res->end_before(*t);
        chosen = nullptr; put(cal, t->res, o->res);
    }, true);
}

void Main::settle()
{
    day = chosen->first(); refresh(); gtk_widget_grab_focus(canvas()->w);
    if (chosen) reveal(*chosen);
}

/* What the sheet for an event said. */
void Main::save_event(OccP o, const CalP &cal, When start, When end, const Wanted &want, const Str &rule, std::optional<int64_t> alarm, bool keep_alarm)
{
    static const char *const ORDER[] = { "SUMMARY", "LOCATION", "URL", "DESCRIPTION" };
    auto fill = [want](ical::Comp &c, const std::set<Str> *only) {
        for (const char *n : ORDER) {
            if (only && !only->count(n)) continue;
            const Str &v = want.at(n);
            if (Str(n) == "URL") c.put("URL", v.empty() ? std::nullopt : std::optional<Str>(v)); else c.put_text(n, v);
        }
    };
    if (!o) {
        ical::ResP r = ical::new_event("", start, end);
        fill(*r->master(), nullptr);
        if (!rule.empty()) r->master()->put("RRULE", rule);
        ical::set_alarm(*r->master(), alarm);
        put(cal, r);
        chosen = made(r, r->master(), start, end, start, cal);
        settle();
        return;
    }
    std::set<Str> changed;
    for (auto &[n, v] : want) if (v != strip(o->comp->text(n))) changed.insert(n);
    bool moved = !(start == o->start && end == o->end);
    Vec<int64_t> al = ical::alarms(*o->comp);
    int64_t was = al.empty() ? -1 : al[0], now_ = alarm.value_or(-1);
    bool ring = !keep_alarm && now_ != was;
    ical::CompP m = o->res->master();
    bool again = m && rule != (m->get("RRULE") ? m->get("RRULE")->value : Str());
    CalP old = shared_of(*o);
    if (!(changed.size() || moved || ring || again || cal != old)) return;
    if (moved && !start.is_day && !o->all_day()) { start = start.in(o->start.zone); end = end.in(o->start.zone); }
    auto done = [this, o, cal, old, start, end, rule, alarm, changed, moved, ring, again, fill](Str how) {
        OccP t = twin(*o);
        ical::ResP r = t->res;
        Vec<ical::CompP> which_ones = how == "one" ? Vec<ical::CompP>{ r->override_(*t) } : r->cal->sub("VEVENT");
        for (auto &c : which_ones) {
            fill(*c, &changed);
            if (ring) ical::set_alarm(*c, alarm);
            ical::Resource::touch(*c);
            if (how == "one" && moved) r->set_span(*c, start, end);
        }
        if (how == "all") {
            if (moved && r->master()) r->move_all(*t, start, end);
            else if (moved) r->set_span(*t->comp, start, end);
            if (again) {
                ical::CompP master = r->master();
                master->put("RRULE", rule.empty() ? std::nullopt : std::optional<Str>(rule));
                if (rule.empty()) {
                    master->drop({ "RDATE", "EXDATE" });
                    std::erase_if(r->cal->kids, [&](const ical::CompP &k) { return k->name == "VEVENT" && k != master; });
                }
            }
        }
        put(cal, r, o->res, old);
        chosen = made(r, t->comp, start, end, how == "one" || !moved ? o->rid : start, cal);
        settle();
    };
    auto go_on = [this, o, cal, old, again, done](Str b) {
        if (b == "Cancel") return;
        if (again || cal != old) done("all"); else which(o, "Do you want to change only this one, or all of them?", done);
    };
    if (fresh(*o)) go_on("");
    else alert(this, "“" + o->title() + "” was changed on the server while you were looking at it.", "If you save, your version takes its place.", { .buttons = { "Cancel", "Save Mine" } }, go_on);
}

/* ---- preferences ---- */
struct Options : Window {
    Options(App *app) : Window(app, "Calendar Preferences", 0, 0, false)
    {
        GtkWidget *g = mk(GTK_TYPE_GRID, { { "row-spacing", 10 }, { "column-spacing", 10 }, { "border-width", 22 } });
        Pairs hours_;
        for (int h = 0; h < 13; h++) hours_.push_back({ std::to_string(h), clock_of(h * 60) });
        struct Choice { const char *text, *key; Pairs values; };
        const Choice rows[] = { { "Weeks begin on:", "week_start", { { "", "The usual day here" }, { "0", "Monday" }, { "6", "Sunday" }, { "5", "Saturday" } } }, { "Days begin at:", "day_start", hours_ },
                                { "Reminder for new events:", "reminder", REMIND }, { "Ask servers for news:", "sync", { { "5", "Every 5 minutes" }, { "15", "Every 15 minutes" }, { "60", "Every hour" }, { "0", "Only by hand" } } } };
        int n = 0;
        for (auto &r : rows) {
            GtkWidget *c = combo(r.values, conf.text("calendar", r.key));
            const char *key = r.key;
            on(c, "changed", [c, key] { conf.set("calendar", key, chosen_id(c)); });
            gtk_grid_attach(GTK_GRID(g), label(r.text, "", { .x = 1 }), 0, n, 1, 1); gtk_grid_attach(GTK_GRID(g), hbox({ c }), 1, n++, 1, 1);
        }
        gtk_grid_attach(GTK_GRID(g), label("The menu bar’s clock decides between 12 and 24 hours. Reminders are\nnotifications, so they also come while Calendar is closed.", "aqua-small dim-label"), 0, n, 2, 1);
        pack(box, g, true); show_all();
    }
    void destroyed() override;
};

void Options::destroyed() { static_cast<Calendar *>(app)->options = nullptr; }

/* ---- the program ---- */
Items Calendar::menus()
{
    return { { "File", Items{ { "New Event…", "win.new", "<Primary>n" }, { "New Calendar…", "win.new-calendar", "<Primary><Shift>n" }, nullptr, { "Subscribe…", "win.subscribe" }, { "Add Account…", "win.add-account" }, nullptr, { "Import…", "win.import", "<Primary>o" }, { "Export…", "win.export" }, nullptr, { "Close", "win.close", "<Primary>w" } } },
             { "Edit", Items{ { "Undo", "win.undo", "<Primary>z" }, { "Redo", "win.redo", "<Primary><Shift>z" }, nullptr, { "Cut", "win.cut", "<Primary>x" }, { "Copy", "win.copy", "<Primary>c" }, { "Paste", "win.paste", "<Primary>v" }, { "Delete", "win.delete" }, nullptr, { "Get Info", "win.info", "<Primary>i" }, nullptr, { "Find", "win.find", "<Primary>f" } } },
             { "View", Items{ { "By Day", "win.view::day", "<Primary>1" }, { "By Week", "win.view::week", "<Primary>2" }, { "By Month", "win.view::month", "<Primary>3" }, nullptr, { "Today", "win.today", "<Primary>t" }, { "Next", "win.next", "<Primary>Right" }, { "Previous", "win.previous", "<Primary>Left" }, { "Go to Day…", "win.go-to", "<Primary><Shift>t" }, nullptr,
                              { "Refresh", "win.refresh", "<Primary>r" }, nullptr, { "Show or Hide Calendars", "win.sidebar", "<Primary><Shift>l" }, { "Show or Hide Toolbar", "win.toggle-toolbar", "<Primary><Alt>t" } } }, ::WINDOW, HELP };
}

int Calendar::command_line(GApplicationCommandLine *cl, const Strs &given)
{
    Strs args = given;
    if (has(args, "--sync")) { quietly(); return 0; }
    Main *w = open_window();
    for (size_t i = 0; i + 1 < args.size(); i++) if (args[i] == "--date") {
        auto d = read_date(args[i + 1]);
        args.erase(args.begin() + i, args.begin() + i + 2);
        if (d) { set_entry(w->search, ""); w->go(*d); }
        break;
    }
    const char *dir = g_application_command_line_get_cwd(cl);
    Str cwd = dir ? dir : "";
    static Re WEB("^(webcals?|https?)://");
    Strs urls, files;
    for (auto &a : args) if (WEB.match(a)) urls.push_back(a);
    if (!urls.empty()) w->act_subscribe(urls[0]);
    for (auto &a : args) if (!has(urls, a) && !a.starts_with("--")) files.push_back(a.starts_with("file:") ? path_of_uri(a) : path_join(cwd, a));
    if (!files.empty()) open_items(files);
    return 0;
}

Main *Calendar::open_window()
{
    if (!window) { store().start(); window = new Main(this); schedule(); sync(); }
    gtk_window_present_with_time(window->w, gtk_get_current_event_time());
    return window;
}

void Calendar::act_preferences()
{
    if (!options) options = new Options(this);
    options->present();
}

void Calendar::sync(std::function<void()> done, bool ask)
{
    if (servers()) store().sync([this, done] {
        if (store().problems.empty()) synced = ical::now();
        if (window) window->refresh();
        if (done) done();
    }, ask);
    else if (done) done();
}

/* In Cheetah the menu bar starts this now and then; elsewhere the program looks after itself while its window is open. */
void Calendar::schedule()
{
    if (in_cheetah()) return;
    if (timer) ::stop(timer);
    int n = conf.whole("calendar", "sync");
    timer = after_s(60 * (n ? n : 60), [this, n] { if (n) sync(nullptr, false); return true; });
}

void Calendar::quietly()
{
    g_application_hold(G_APPLICATION(app));
    sync([this] { store().save(); g_application_release(G_APPLICATION(app)); }, false);
}

void Calendar::open_items(const Strs &paths)
{
    Main *w = open_window();
    struct Good { Str path, data; int n; };
    Vec<Good> good;
    for (auto &p : paths) {
        try {
            Str data = read_file(p);
            int n = 0;
            for (auto &c : ical::parse(data)) n += (int)ical::Resource::split(c).size();
            good.push_back({ p, data, n });
        } catch (const ical::Bad &) { alert(w, "“" + base_name(p) + "” could not be read.", "It is not a calendar."); }
        catch (const Trouble &e) { alert(w, "“" + base_name(p) + "” could not be read.", e.what()); }
    }
    int n = 0;
    for (auto &g : good) n += g.n;
    Vec<CalP> cals;
    for (auto &c : store().calendars) if (c->editable()) cals.push_back(c);
    if (good.empty()) return;
    if (!n) { alert(w, "There are no events in “" + base_name(good[0].path) + "”."); return; }
    Pairs pairs{ { "", "New Calendar" } };
    for (auto &c : cals) pairs.push_back({ c->id, c->name });
    GtkWidget *pick = combo(pairs, cals.empty() ? Str() : w->default_calendar()->id);
    Str what;
    ical::ResP one;
    if (n == 1) {
        one = ical::Resource::split(ical::parse(good[0].data)[0])[0];
        what = "“" + one->cal->sub("VEVENT")[0]->text("SUMMARY") + "”";
    } else what = fmt("%d events", n);
    GtkWidget *d = alert(w, "Add " + what + " to your calendar?", "An event you have already is replaced by the one in the file.", { .buttons = { "Cancel", "Add" }, .icon = "calendar", .extra = hbox({ label("Calendar:"), pick }) },
        [this, w = Keep<Main>(w), good, cals, pick = Ref<GtkWidget>(pick), n](Str b) {
            if (b != "Add" || w->gone) return;
            CalP into;
            for (auto &c : cals) if (c->id == chosen_id(pick)) { into = c; break; }
            if (!into) { Str name_ = base_name(good[0].path); if (name_.ends_with(".ics")) name_.resize(name_.size() - 4); into = store().add_named(name_); }
            for (auto &g : good) store().import_text(into, g.data);
            if (n != 1) return;
            for (auto &g : good) {
                if (!g.n) continue;
                Str uid = ical::Resource::split(ical::parse(g.data)[0])[0]->uid;
                for (auto &[k, r] : into->res) if (r->master() && r->uid == uid) { w->go(here(ical::instant(r->span(*r->master()).first)).date()); return; }
            }
        });
    if (GtkWidget *add = gtk_dialog_get_widget_for_response(GTK_DIALOG(d), 2)) gtk_widget_grab_focus(add);
}

PROGRAM(Calendar)
