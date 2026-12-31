/* Displays, Energy Saver, Keyboard, Mouse and Sound. */
#include "preferences.h"
#include "audio.h"
#include "displays.h"
#include "pointers.h"

namespace prefs {
using displays::Output;
using displays::Outputs;

struct Displays : Pane {
    Outputs outs, was;
    int at = 0;
    std::optional<std::array<double, 4>> drag;      // where the pointer and the display were
    std::array<double, 3> view{};                   // scale and offsets of the map
    bool quiet = false;
    GtkWidget *map, *name, *res, *rate, *turn, *zoom, *hint, *used, *main, *mirror, *both, *ok, *back;

    void build() override
    {
        map = gtk_drawing_area_new(); size(map, 520, 200);
        gtk_widget_add_events(map, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_BUTTON1_MOTION_MASK);
        on(map, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); });
        on(map, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { press(e->x, e->y); });
        on(map, "motion-notify-event", [this](GtkWidget *, GdkEventMotion *e) { motion(e->x, e->y); });
        on(map, "button-release-event", [this](GtkWidget *, GdkEventButton *e) { release(e->x, e->y); });
        add(map);
        name = strong("");
        res = gtk_combo_box_text_new(); rate = gtk_combo_box_text_new();
        turn = combo({ { "normal", "Standard" }, { "left", "Turned left" }, { "right", "Turned right" }, { "inverted", "Upside down" } });
        zoom = gtk_combo_box_text_new(); hint = small("");
        used = gtk_check_button_new_with_label("Use this display"); main = gtk_check_button_new_with_label("Main display, with the menu bar and Dock");
        form();
        row("Display:", { name }); row("Resolution:", { res, label("at"), rate }); row("Size of everything:", { zoom, hint }); row("Rotation:", { turn }); row(nullptr, { vbox({ used, main }, { .spacing = 4 }) });
        mirror = gtk_check_button_new_with_label("Mirror displays");
        for (auto &[c, what] : { std::pair{ res, "mode" }, { rate, "rate" }, { turn, "rotation" }, { zoom, "zoom" } })
            on(c, "changed", [this, c = c, what = what] { Str v = combo_id(c); if (!v.empty()) change(what, v); });
        on(used, "toggled", [this] { change("on", yes(active(used))); });
        on(main, "toggled", [this] { if (active(main)) change("primary", "true"); });
        on(mirror, "toggled", [this] { change("mirror", yes(active(mirror))); });
        GtkWidget *bar = check("menubar", "every_display", "Menu bar"), *dock = check("dock", "every_display", "Dock");
        both = hbox({ label("On every display:"), bar, dock }, { .spacing = 12 }); gtk_widget_set_halign(both, GTK_ALIGN_CENTER); gtk_widget_show_all(both); gtk_widget_set_no_show_all(both, true);
        if (is_dir("/sys/class/backlight")) { Strs d = list_dir("/sys/class/backlight"); if (!d.empty()) row("Brightness:", { brightness(d[0]) }); }
        Rows hours;
        for (int m = 0; m < 24 * 60; m += 30) { Str t = fmt("%02d:%02d", m / 60, m % 60); hours.emplace_back(t, t); }
        row("Night Light:", { radios("nightlight", "mode", { { "off", "Off" }, { "on", "On" }, { "schedule", "By the clock" } }) });
        row(nullptr, { label("From"), pop("nightlight", "from", hours), label("to"), pop("nightlight", "to", hours) });
        row("Colours:", { pop("nightlight", "warmth", { { "5000", "A little warmer" }, { "4000", "Warmer" }, { "3000", "Much warmer" } }) }, "Warmer colours are easier on the eyes in the evening. They do not show in screenshots.");
        add(both);
        ok = button("Apply", [this] { apply(); }, true); back = button("Undo Changes", [this] { load(); });
        add(hbox({ mirror, nullptr, button("Detect Displays", [this] { detect(); }), back, ok }));
        load();
    }

    GtkWidget *brightness(const Str &d)
    {
        Str base = "/sys/class/backlight/" + d + "/";
        auto num = [base](const char *n) { return to_real(strip(read_or(base + n, "0"))).value_or(0); };
        GtkWidget *s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 1, 100, 1); gtk_scale_set_draw_value(GTK_SCALE(s), false); size(s, 230, -1);
        if (num("max_brightness") > 0) gtk_range_set_value(GTK_RANGE(s), num("brightness") * 100 / num("max_brightness"));
        on(s, "value-changed", [s, d, num] {
            if (dry()) return;
            GVariant *v = g_variant_new("(ssu)", "backlight", d.c_str(), (guint32)std::max(1., std::floor(num("max_brightness") * gtk_range_get_value(GTK_RANGE(s)) / 100)));
            auto bus = own(g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, nullptr));
            if (!bus.p) { g_variant_unref(g_variant_ref_sink(v)); return; }
            g_dbus_connection_call(bus, "org.freedesktop.login1", "/org/freedesktop/login1/session/auto", "org.freedesktop.login1.Session", "SetBrightness", v, nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr, nullptr);
        });
        return hbox({ s });
    }

    Vec<Output *> live() { Vec<Output *> v; for (auto &o : outs) if (o.connected && !o.modes.empty()) v.push_back(&o); return v; }
    Output *one() { auto r = live(); return r.empty() ? nullptr : r[std::min(at, (int)r.size() - 1)]; }
    int lit() { int n = 0; for (auto *o : live()) n += o->on; return n; }
    bool mirrored()
    {
        Vec<Output *> v;
        for (auto *o : live()) if (o->on) v.push_back(o);
        return v.size() > 1 && std::all_of(v.begin(), v.end(), [&](auto *o) { return o->x == v[0]->x && o->y == v[0]->y; });
    }
    void load()
    {
        outs = displays::read(); was = outs;
        at = 0;
        auto r = live();
        for (size_t n = 0; n < r.size(); n++) if (r[n]->primary) { at = (int)n; break; }
        show_one();
    }
    void show_one()
    {
        Output *o = one();
        quiet = true;
        combo_clear(res); combo_clear(rate); combo_clear(zoom);
        bool many = live().size() > 1;
        if (o) {
            set_label(name, o->title() == o->name ? o->title() : o->title() + " (" + o->name + ")");
            for (auto &[m, r] : o->modes) combo_add(res, m, swap_all(m, "x", " × ") + (m == o->best ? " (best)" : ""));
            Str mode = o->mode.empty() ? o->best : o->mode;
            set_id(res, mode);
            if (auto *r = o->rates(mode)) for (double v : *r) combo_add(rate, fmt("%.2f", v), v ? fmt("%s Hz", fmt("%g", std::nearbyint(v * 10) / 10)) : "Standard");
            if (!set_id(rate, fmt("%.2f", o->rate))) gtk_combo_box_set_active(GTK_COMBO_BOX(rate), 0);
            int best = o->suggested();
            std::set<int> sizes(displays::SIZES.begin(), displays::SIZES.end()); sizes.insert(o->zoom);
            for (int z : sizes) combo_add(zoom, std::to_string(z), fmt("%d%%%s", z, z == 100 ? " (normal)" : z == best ? " (suggested)" : ""));
            set_id(zoom, std::to_string(o->zoom));
            set_label(hint, o->zoom == 100 ? "" : fmt("like %d × %d", o->size().first, o->size().second));
            set_id(turn, o->rotation); set_active(used, o->on); set_active(main, o->primary);
        } else set_label(name, "No display can be changed here.");
        gtk_widget_set_visible(both, many);
        for (auto *x : { res, rate, zoom, turn, main }) sensitive(x, o && o->on);
        sensitive(used, many && o && (!o->on || lit() > 1)); gtk_widget_set_visible(mirror, many); gtk_widget_set_no_show_all(mirror, !many); set_active(mirror, mirrored());
        bool differ = displays::plan(outs) != displays::plan(was); sensitive(ok, differ); sensitive(back, differ);
        quiet = false; gtk_widget_queue_draw(map);
    }
    void change(const Str &what, const Str &v)
    {
        Output *o = one();
        if (quiet || !o) return;
        bool flag = v == "true";
        if (what == "rate") o->rate = to_real(v).value_or(0);
        else if (what == "zoom") o->zoom = atoi(v.c_str());
        else if (what == "mode") { o->mode = v; o->rate = o->fastest(v); }
        else if (what == "rotation") o->rotation = v;
        else if (what == "primary") { for (auto &x : outs) x.primary = &x == o; }
        else if (what == "mirror") set_mirror(flag);
        else if (what == "on") {
            if (flag) {
                o->on = true;
                if (o->mode.empty()) o->mode = o->best;
                if (!o->rate) o->rate = o->fastest(o->mode);
                int x = 0;
                for (auto *q : live()) if (q->on && q != o) x = std::max(x, q->x + q->size().first);
                o->x = x; o->y = 0;
            } else { o->on = false; o->primary = false; }
        }
        if ((what == "mode" || what == "rotation" || what == "zoom" || what == "on") && !mirrored()) settle();
        displays::tidy(outs); show_one();
    }
    void set_mirror(bool on)
    {
        auto v = live();
        v.erase(std::remove_if(v.begin(), v.end(), [](auto *o) { return !o->on; }), v.end());
        if (on) {
            v = live();
            Str best;
            long most[2] = { -1, -1 };
            for (auto &[m, r] : v[0]->modes) {
                if (!std::all_of(v.begin(), v.end(), [&](auto *o) { return o->rates(m); })) continue;
                Strs n = split(m, "x");
                long a = atol(n[0].c_str()), b = n.size() > 1 ? atol(n[1].c_str()) : 0;
                if (a > most[0] || (a == most[0] && b > most[1])) { most[0] = a; most[1] = b; best = m; }
            }
            if (best.empty()) { alert(win, "These displays have no resolution in common."); return; }
            for (auto *o : v) { o->on = true; o->mode = best; o->rate = o->fastest(best); o->x = o->y = 0; o->rotation = "normal"; o->zoom = 100; }
        } else {
            int x = 0;
            for (auto *o : live()) { o->mode = o->best; o->rate = o->fastest(o->best); o->x = x; o->y = 0; x += o->size().first; }
        }
    }
    /* Displays must touch and not overlap: push the moved one to the nearest edge of the others. */
    void settle(Output *moved = nullptr)
    {
        Vec<Output *> on;
        for (auto *o : live()) if (o->on) on.push_back(o);
        if (on.size() < 2) return;
        Vec<Output *> todo = moved ? Vec<Output *>{ moved } : Vec<Output *>(on.begin() + 1, on.end()), done;
        for (auto *o : on) if (std::find(todo.begin(), todo.end(), o) == todo.end()) done.push_back(o);
        for (auto *o : todo) {
            auto [w, h] = o->size();
            std::optional<std::array<int, 3>> best;
            for (auto *p : done) {
                auto [pw, ph] = p->size();
                const std::pair<int, int> at[] = { { p->x + pw, o->y }, { p->x - w, o->y }, { o->x, p->y + ph }, { o->x, p->y - h } };
                for (auto [x, y] : at) {
                    if (x == p->x + pw || x == p->x - w) {
                        y = std::min(std::max(y, p->y - h + 40), p->y + ph - 40);
                        for (int a : { p->y, p->y + ph - h }) if (std::abs(a - y) < 90) { y = a; break; }
                    } else {
                        x = std::min(std::max(x, p->x - w + 40), p->x + pw - 40);
                        for (int a : { p->x, p->x + pw - w }) if (std::abs(a - x) < 90) { x = a; break; }
                    }
                    if (std::any_of(done.begin(), done.end(), [&](auto *q) { return x < q->x + q->size().first && q->x < x + w && y < q->y + q->size().second && q->y < y + h; })) continue;
                    int d = std::abs(x - o->x) + std::abs(y - o->y);
                    if (!best || d < (*best)[0]) best = { d, x, y };
                }
            }
            if (best) { o->x = (*best)[1]; o->y = (*best)[2]; }
            done.push_back(o);
        }
    }
    /* --- the map of displays */
    std::array<double, 3> scale()
    {
        int x0 = 0, y0 = 0, x1 = 1920, y1 = 1080;
        bool any = false;
        for (auto *o : live()) {
            if (!o->on) continue;
            auto [w, h] = o->size();
            if (!any) { x0 = o->x; y0 = o->y; x1 = o->x + w; y1 = o->y + h; any = true; }
            x0 = std::min(x0, o->x); y0 = std::min(y0, o->y); x1 = std::max(x1, o->x + w); y1 = std::max(y1, o->y + h);
        }
        int W = gtk_widget_get_allocated_width(map), H = gtk_widget_get_allocated_height(map);
        double k = std::min({ (W - 60.) / std::max(1, x1 - x0), (H - 50.) / std::max(1, y1 - y0), .09 });
        return { k, (W - (x1 - x0) * k) / 2 - x0 * k, (H - (y1 - y0) * k) / 2 - y0 * k };
    }
    void draw(cairo_t *cr)
    {
        int W = gtk_widget_get_allocated_width(map), H = gtk_widget_get_allocated_height(map);
        cairo_set_source_rgb(cr, .72, .75, .80); cairo_rectangle(cr, 0, 0, W, H); cairo_fill(cr);
        cairo_set_source_rgba(cr, 0, 0, 0, .45); cairo_set_line_width(cr, 1); cairo_rectangle(cr, .5, .5, W - 1, H - 1); cairo_stroke(cr);
        if (!drag) view = scale();
        auto [k, ox, oy] = view;
        Output *cur = one();
        auto all = live();
        std::stable_sort(all.begin(), all.end(), [cur](auto *a, auto *b) { return (a == cur) < (b == cur); });
        for (auto *o : all) {
            if (!o->on) continue;
            auto [ww0, hh0] = o->size();
            int x = (int)(o->x * k + ox), y = (int)(o->y * k + oy), ww = (int)(ww0 * k), hh = (int)(hh0 * k);
            RGB c = accent_rgb();
            Gradient g(0, y, 0, y + hh);
            for (auto [s, v] : { std::pair{ 0., .55 }, { 1., .2 } }) g.stop(s, std::min(1., c[0] + v), std::min(1., c[1] + v), std::min(1., c[2] + v));
            g.use(cr); cairo_rectangle(cr, x, y, ww, hh); cairo_fill_preserve(cr);
            if (o == cur) cairo_set_source_rgb(cr, 0, 0, 0); else cairo_set_source_rgb(cr, .35, .4, .5);
            cairo_set_line_width(cr, o == cur ? 2 : 1); cairo_stroke(cr);
            if (o->primary) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 1, y + 1, ww - 2, std::max(3., hh * .06)); cairo_fill(cr); }
            auto lay = own(gtk_widget_create_pango_layout(w, o->title().c_str()));
            pango_layout_set_width(lay, (ww - 8) * PANGO_SCALE); pango_layout_set_ellipsize(lay, PANGO_ELLIPSIZE_END); pango_layout_set_alignment(lay, PANGO_ALIGN_CENTER);
            cairo_set_source_rgb(cr, 0, 0, 0); cairo_move_to(cr, x + 4, y + hh / 2. - 8); pango_cairo_show_layout(cr, lay);
        }
    }
    int hit(double x, double y)
    {
        auto [k, ox, oy] = scale();
        auto all = live();
        for (int n = (int)all.size() - 1; n >= 0; n--) {
            auto *o = all[n];
            auto [w, h] = o->size();
            if (o->on && o->x * k + ox <= x && x < (o->x + w) * k + ox && o->y * k + oy <= y && y < (o->y + h) * k + oy) return n;
        }
        return -1;
    }
    void press(double x, double y)
    {
        int n = hit(x, y);
        if (n < 0) {
            auto all = live();
            for (size_t i = 0; i < all.size(); i++) if (!all[i]->on) { if (one() && one()->on) at = (int)i; break; }
            show_one(); return;
        }
        at = n; show_one();
        if (lit() > 1 && !mirrored()) { Output *o = one(); view = scale(); drag = { x, y, (double)o->x, (double)o->y }; }
    }
    void motion(double x, double y)
    {
        if (!drag) return;
        auto [px, py, ox, oy] = *drag;
        Output *o = one();
        o->x = (int)(ox + (x - px) / view[0]); o->y = (int)(oy + (y - py) / view[0]); gtk_widget_queue_draw(map);
    }
    void release(double x, double y)
    {
        if (!drag) return;
        auto [px, py, ox, oy] = *drag;
        Output *o = one();
        if ((x - px) * (x - px) + (y - py) * (y - py) > 16) { settle(o); displays::tidy(outs); }
        else { o->x = (int)ox; o->y = (int)oy; }
        drag.reset(); show_one();
    }
    void reload_in(int ms) { after(ms, [me = Keep<Displays>(this)] { if (!me->gone) me->load(); }); }
    void detect() { if (displays::restore(true)) reload_in(800); else load(); }

    void apply()
    {
        Outputs old = was, now = outs;
        run_async(displays::plan(outs), [me = Keep<Displays>(this), old, now](int st, Str out, Str err) {
            if (st) {                                       // xrandr stops half way, perhaps with a display switched off
                bool zoomed = std::any_of(now.begin(), now.end(), [](auto &o) { return o.zoom != 100; });
                Str why = zoomed && has(err, "Transform") ? "The graphics driver of this computer cannot show things at another size." : err.empty() ? out : err;
                run_async(displays::plan(old), [me, why](int, Str, Str) { if (me->gone) return; me->load(); alert(me->win, "The displays could not be changed.", why); });
                return;
            }
            after(700, [me, old, now] { if (!me->gone) me->ask(old, now); });
        });
    }
    void ask(const Outputs &old, const Outputs &now)
    {
        struct Count { int left = 15; guint src = 0; GtkWidget *d = nullptr; };
        auto c = std::make_shared<Count>();
        GtkWidget *words = note("", 50);
        auto tick = [c, words = Ref<GtkWidget>(words)] {
            set_label(words, fmt("The earlier settings come back by themselves in %d seconds.", c->left--));
            if (c->left < 0) { c->src = 0; if (c->d) gtk_dialog_response(GTK_DIALOG(c->d), 1); return false; }
            return true;
        };
        tick(); c->src = after_s(1, tick);
        c->d = alert(win, "Do you want to keep these display settings?", "", { .buttons = { "Revert", "Keep" }, .icon = "pref-displays", .def = "Keep", .extra = words },
                     [me = Keep<Displays>(this), c, old, now](Str b) {
            ::stop(c->src);
            if (b == "Keep") { displays::save(now); if (!me->gone) me->load(); }
            else run_async(displays::plan(old), [me](int, Str, Str) { me->reload_in(500); });
        });
    }
};

static const int TIMES[] = { 1, 2, 3, 5, 10, 15, 20, 30, 45, 60, 90, 120, 180, 0 };
static const int NTIMES = sizeof TIMES / sizeof *TIMES;
static const char *SUPPLIES = "/sys/class/power_supply";

struct Energy : Pane {
    GtkWidget *power;
    guint timer = 0;

    void build() override
    {
        Strs s = list_dir(SUPPLIES);
        bool bat = std::any_of(s.begin(), s.end(), [](auto &n) { return n.starts_with("BAT"); });
        power = strong(""); add(power); look(); timer = after_s(20, [this] { look(); return true; });
        form();
        row("Put the display to sleep after:", { times("blank") });
        line(); form();
        row(!bat ? "Put the computer to sleep after:" : "On the power adapter, sleep after:", { times("sleep_ac") });
        if (bat) row("On the battery, sleep after:", { times("sleep_battery") });
        if (bat || exists("/proc/acpi/button/lid")) row("When the lid is closed:", { pop("power", "lid", { { "suspend", "Sleep" }, { "lock", "Lock the screen" }, { "nothing", "Do nothing" } }) });
        row("When the power button is pressed:", { pop("power", "button", { { "ask", "Ask what to do" }, { "sleep", "Sleep" }, { "shutdown", "Shut down" }, { "nothing", "Do nothing" } }) });
        row(nullptr, { check("power", "lock_on_sleep", "Ask for my password after sleep") });
        add(label("Playing movies and programs that ask for it keep the computer awake.", "aqua-small", { .x = .5 }));
    }
    GtkWidget *times(const char *key)
    {
        GtkWidget *s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, NTIMES - 1, 1); gtk_scale_set_draw_value(GTK_SCALE(s), false); size(s, 230, -1);
        GtkWidget *t = small(""); gtk_label_set_width_chars(GTK_LABEL(t), 12);
        for (int n = 0; n < NTIMES; n++) gtk_scale_add_mark(GTK_SCALE(s), n, GTK_POS_BOTTOM, nullptr);
        auto chosen = [s] { return TIMES[std::clamp((int)nearest(gtk_range_get_value(GTK_RANGE(s))), 0, NTIMES - 1)]; };
        auto show = [t, chosen] { int v = chosen(); set_label(t, !v ? "Never" : v < 90 ? fmt("%d minute%s", v, v == 1 ? "" : "s") : fmt("%g hours", v / 60.)); };
        auto read = [s, key, show] {
            int v = conf.whole("power", key), n = NTIMES - 1;
            if (v > 0) { n = 0; for (int i = 1; i < NTIMES - 1; i++) if (std::abs(TIMES[i] - v) < std::abs(TIMES[n] - v)) n = i; }
            gtk_range_set_value(GTK_RANGE(s), n); show();
        };
        bool first = true;
        follow(s, [this, key, read, first]() mutable { if (first || !waiting("power", key)) read(); first = false; });
        on(s, "value-changed", [this, key, show, chosen] { show(); put_soon("power", key, std::to_string(chosen())); });
        return hbox({ s, t }, { .spacing = 8 });
    }
    void look()
    {
        Str text = "Power adapter";
        Strs s = list_dir(SUPPLIES);
        std::sort(s.begin(), s.end());
        for (auto &n : s) {
            if (!n.starts_with("BAT")) continue;
            Str d = path_join(SUPPLIES, n);
            try { text = "Battery: " + strip(read_file(d + "/capacity")) + "%, " + lower(strip(read_file(d + "/status"))); } catch (const Trouble &) {}
        }
        set_label(power, "Power source — " + text);
    }
    void closed() override { ::stop(timer); }
};

struct Layouts { Rows names; std::map<Str, Rows> variants; };
/* Layouts and their variants, from the X keyboard rules. */
static Layouts xkb_lists()
{
    Layouts l;
    static const Re variant("(\\S+): (.*)");
    Str text = read_or("/usr/share/X11/xkb/rules/evdev.lst"), sect;
    if (text.empty()) return { { { "us", "English (US)" } }, {} };
    for (auto &line : lines_of(text)) {
        if (line.starts_with("! ")) { sect = strip(cut(line, 2)); continue; }
        Strs p = words_of(line, 1);
        if (p.size() < 2) continue;
        if (sect == "layout" && p[0] != "custom") l.names.emplace_back(p[0], p[1]);
        else if (sect == "variant") if (Match m = variant.match(p[1])) l.variants[m[1]].emplace_back(p[0], m[2]);
    }
    std::stable_sort(l.names.begin(), l.names.end(), [](auto &a, auto &b) { return a.second < b.second; });
    return l;
}

struct Keyboard : Pane {
    Layouts x;
    std::map<Str, Str> by;
    Ref<GtkListStore> store;
    GtkWidget *list, *rm;
    bool filling = false;
    static inline const Rows CAPS = { { "", "Caps Lock" }, { "ctrl:nocaps", "Control" }, { "caps:super", "Command (Super)" }, { "caps:escape", "Escape" }, { "compose:caps", "Compose" }, { "caps:none", "Nothing" } };
    static inline const Rows SWAP = { { "", "No key" }, { "grp:win_space_toggle", "Super-Space" }, { "grp:alt_shift_toggle", "Alt-Shift" }, { "grp:ctrl_shift_toggle", "Control-Shift" }, { "grp:toggle", "Right Alt" } };

    void build() override
    {
        form();
        GtkWidget *repeat = check("keyboard", "repeat", "Repeat keys that are held down");
        Slide rate = slide("keyboard", "repeat_rate", 5, 70, 1, { .left = "Slow", .right = "Fast" }), delay = slide("keyboard", "repeat_delay", 150, 1000, 25, { .left = "Short", .right = "Long" });
        while_ticked(repeat, [rate, delay](bool on) { sensitive(rate, on); sensitive(delay, on); });
        row(nullptr, { repeat }); row("Key repeat rate:", { rate.box }); row("Delay until repeat:", { delay.box });
        row(nullptr, { mk(GTK_TYPE_ENTRY, { { "placeholder-text", "Type here to test the settings" }, { "width-chars", 34 } }) });
        line();
        x = xkb_lists();
        for (auto &[k, n] : x.names) by[k] = n;
        store = own(gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING));
        list = tree(store); gtk_tree_view_set_reorderable(GTK_TREE_VIEW(list), true);
        column(list, "", 2, { { "xpad", 6 } });
        GtkWidget *s = framed(list, 290, 86);
        rm = button("Remove", [this] { remove(); }); form();
        row("Keyboard layouts:", { hbox({ X(s), vbox({ button("Add…", [this] { add_layout(); }), rm }, { .spacing = 6 }) }) }, "The first is used at login. Drag to change the order.");
        row("Switch layouts with:", { option(SWAP, { "grp:" }) }); row("The Caps Lock key acts as:", { option(CAPS, { "caps:", "ctrl:nocaps", "compose:caps" }) });
        row(nullptr, { check("keyboard", "numlock", "Turn on Num Lock at login") });
        add(hbox({ nullptr, button("Shortcuts…", [this] { later("shortcuts"); }), button("Key Caps", [] { spawn({ "cheetah-keycaps" }); }), nullptr }));
        fill();
        on(store.p, "row-deleted", [this] { idle([me = Keep<Keyboard>(this)] { if (!me->gone) me->keep(); }); });
    }
    void later(const Str &pane) { after(0, [w = Keep<Prefs>(win), pane] { if (!w->gone) w->open_pane(pane); }); }
    void add_row(const Str &a, const Str &v, const Str &n) { gtk_list_store_insert_with_values(store, nullptr, -1, 0, a.c_str(), 1, v.c_str(), 2, n.c_str(), -1); }
    void fill()
    {
        Str l = conf.text("keyboard", "layout"), v = conf.text("keyboard", "variant");
        if (l.empty()) {
            static const Re re("(\\w+):\\s*(\\S+)");
            std::map<Str, Str> q;
            for (auto &m : re.all(asked({ "setxkbmap", "-query" }))) q[m[1]] = m[2];
            l = q.count("layout") ? q["layout"] : "us"; v = q["variant"];
        }
        filling = true; gtk_list_store_clear(store);
        Strs vs = split(v, ","), ls = split(l, ",");
        for (size_t n = 0; n < ls.size(); n++) {
            Str a = ls[n], y = n < vs.size() ? vs[n] : "", title = by.count(a) ? by[a] : a;
            for (auto &[k, t] : x.variants[a]) if (k == y) title = t;
            add_row(a, y, title);
        }
        filling = false; sensitive(rm, count(store) > 1);
    }
    void keep()
    {
        if (filling || !count(store)) return;
        auto *m = GTK_TREE_MODEL(store.p);
        Strs l, v;
        GtkTreeIter i;
        for (bool more = gtk_tree_model_get_iter_first(m, &i); more; more = gtk_tree_model_iter_next(m, &i)) { l.push_back(cell_text(m, &i, 0)); v.push_back(cell_text(m, &i, 1)); }
        conf.set_many("keyboard", { { "layout", join(",", l) }, { "variant", join(",", v) } }); sensitive(rm, count(store) > 1);
    }
    void remove()
    {
        if (count(store) < 2) return;
        GtkTreeIter i;
        if (selected(list, &i) || gtk_tree_model_iter_nth_child(GTK_TREE_MODEL(store.p), &i, nullptr, count(store) - 1)) gtk_list_store_remove(store, &i);
    }
    void add_layout()
    {
        struct Row { Str a, v, n; };
        Vec<Row> rows;
        for (auto &[a, n] : x.names) rows.push_back({ a, "", n });
        for (auto &[a, vs] : x.variants) if (by.count(a)) for (auto &[v, n] : vs) rows.push_back({ a, v, n });
        std::stable_sort(rows.begin(), rows.end(), [](auto &a, auto &b) { return a.n < b.n; });
        auto st = own(gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING));
        for (auto &r : rows) gtk_list_store_insert_with_values(st, nullptr, -1, 0, r.a.c_str(), 1, r.v.c_str(), 2, r.n.c_str(), -1);
        GtkWidget *find = mk(GTK_TYPE_SEARCH_ENTRY, { { "placeholder-text", "Language or country" } });
        auto flt = own(gtk_tree_model_filter_new(GTK_TREE_MODEL(st.p), nullptr));
        using Text = std::function<Str()>;
        auto *typed = new Text([find] { return fold(entry_text(find)); });
        gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(flt.p), [](GtkTreeModel *m, GtkTreeIter *i, gpointer d) -> gboolean {
            Str name = fold(cell_text(m, i, 2));
            for (auto &w : words_of((*(Text *)d)())) if (!has(name, w)) return false;
            return true;
        }, typed, [](gpointer d) { delete (Text *)d; });
        GtkWidget *t = mk(GTK_TYPE_TREE_VIEW, { { "model", flt.p }, { "headers-visible", false }, { "enable-search", false } });
        column(t, "", 2);
        GtkWidget *s = framed(t, 340, 220);
        on(find, "search-changed", [flt] { gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(flt.p)); });
        GtkWidget *d = alert(win, "Add a keyboard layout:", "", { .buttons = { "Cancel", "Add" }, .icon = "pref-keyboard", .def = "", .extra = vbox({ find, s }, { .spacing = 8 }) }, [me = Keep<Keyboard>(this), t](Str b) {
            GtkTreeIter i;
            GtkTreeModel *m;
            if (b != "Add" || me->gone || count(me->store) >= 4 || !gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(t)), &m, &i)) return;
            me->add_row(cell_text(m, &i, 0), cell_text(m, &i, 1), cell_text(m, &i, 2)); me->keep();
        });
        on(t, "row-activated", [d] { gtk_dialog_response(GTK_DIALOG(d), 2); });
        gtk_widget_grab_focus(find);
    }
    /* one of the xkb options, leaving the others alone */
    GtkWidget *option(const Rows &rows, const Strs &mine)
    {
        GtkWidget *c = gtk_combo_box_text_new();
        for (auto &[k, t] : rows) combo_add(c, k.empty() ? "-" : k, t);
        auto get = [] { Strs v; for (auto &o : split(conf.text("keyboard", "options"), ",")) if (!o.empty()) v.push_back(o); return v; };
        auto ours = [rows](const Str &o) { return std::any_of(rows.begin(), rows.end(), [&](auto &r) { return r.first == o; }); };
        follow(c, [c, get, ours] { Str now = "-"; for (auto &o : get()) if (ours(o)) { now = o; break; } set_id(c, now); });
        on(c, "changed", [this, c, get, ours] {
            Strs v;
            for (auto &o : get()) if (!ours(o)) v.push_back(o);
            if (combo_id(c) != "-") v.push_back(combo_id(c));
            put("keyboard", "options", join(",", v));
        });
        return c;
    }
};

struct Mouse : Pane {
    bool lit = false;
    guint32 last = 0;
    GtkWidget *test;
    gulong plugged[2] = { 0, 0 };
    guint again = 0;

    /* one slider for each device when there are several, otherwise one for all */
    void speeds()
    {
        auto all = pointers::list();
        if (all.empty() || (all.size() == 1 && !conf.raw("mouse_speed", all[0].key.c_str()))) {
            row("Tracking speed:", { slide("mouse", "speed", -1.0, 1.0, .05, { .left = "Slow", .right = "Fast", .marks = { 0 } }).box });
            return;
        }
        int at = 0;
        for (auto &p : all) {
            row((p.kind + " speed:").c_str(), { vbox({ speed_of(p.key), note(p.name, 60) }, { .spacing = 1 }) });
            while (!gtk_grid_get_child_at(GTK_GRID(grid), 0, at)) at++;
            gtk_widget_set_margin_top(gtk_grid_get_child_at(GTK_GRID(grid), 0, at++), 4);   /* level with the slider, not the name under it */
        }
    }
    /* a device that has no speed of its own yet shows the one for all */
    GtkWidget *speed_of(const Str &key)
    {
        GtkWidget *s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -1.0, 1.0, .05);
        gtk_scale_set_draw_value(GTK_SCALE(s), false); size(s, 230, -1);
        gtk_scale_add_mark(GTK_SCALE(s), 0, GTK_POS_BOTTOM, nullptr);
        bool first = true;
        follow(s, [this, s, key, first]() mutable {
            if (first || !waiting("mouse_speed", key.c_str()))
                gtk_range_set_value(GTK_RANGE(s), conf.real("mouse_speed", key.c_str(), conf.real("mouse", "speed")));
            first = false;
        });
        on(s, "value-changed", [this, s, key] { put_soon("mouse_speed", key.c_str(), real_text(std::nearbyint(gtk_range_get_value(GTK_RANGE(s)) * 1000) / 1000)); });
        return hbox({ small("Slow"), s, small("Fast") }, { .spacing = 6 });
    }
    /* something was plugged in or pulled out: draw the pane again, once it has settled */
    static void devices_changed(GdkSeat *, GdkDevice *, gpointer d)
    {
        auto *me = (Mouse *)d;
        if (me->again) ::stop(me->again);
        me->again = after(800, [me] { me->again = 0; me->win->open_pane("mouse", true); });
    }
    void closed() override
    {
        GdkSeat *seat = gdk_display_get_default_seat(gdk_display_get_default());
        for (gulong id : plugged) if (id) g_signal_handler_disconnect(seat, id);
        if (again) ::stop(again);
    }

    void build() override
    {
        GdkSeat *seat = gdk_display_get_default_seat(gdk_display_get_default());
        plugged[0] = g_signal_connect(seat, "device-added", G_CALLBACK(devices_changed), this);
        plugged[1] = g_signal_connect(seat, "device-removed", G_CALLBACK(devices_changed), this);
        form();
        speeds();
        GtkWidget *s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -900, -150, 25); gtk_scale_set_draw_value(GTK_SCALE(s), false); size(s, 230, -1);
        bool first = true;
        follow(s, [this, s, first]() mutable { if (first || !waiting("mouse", "double_click")) gtk_range_set_value(GTK_RANGE(s), -conf.whole("mouse", "double_click")); first = false; });
        on(s, "value-changed", [this, s] { put_soon("mouse", "double_click", std::to_string(-(int)gtk_range_get_value(GTK_RANGE(s)))); });
        row("Double-click speed:", { hbox({ small("Slow"), s, small("Fast") }, { .spacing = 6 }) });
        test = gtk_drawing_area_new(); size(test, 230, 54); gtk_widget_add_events(test, GDK_BUTTON_PRESS_MASK);
        on(test, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); });
        on(test, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { click(e); return true; });
        row("Test:", { test });
        line(); form();
        row("Buttons:", { radios("mouse", "left_handed", { { "false", "Right-handed" }, { "true", "Left-handed" } }) });
        row("Touchpad:", { vbox({ check("mouse", "tap", "Tap to click"), check("mouse", "natural", "Move the contents with my fingers when scrolling") }, { .spacing = 4 }) });
        row(nullptr, { check("mouse", "ctrl_click", "In the Finder, Control-click opens the shortcut menu") });
        row("Moving windows:", { pop("windows", "mouse_modifier", { { "Super", "Super and drag" }, { "Alt", "Alt and drag" }, { "None", "Title bar only" } }) });
    }
    void click(GdkEventButton *e)
    {
        if (e->button != 1 || e->type != GDK_BUTTON_PRESS) return;
        if (e->time - last <= (guint32)conf.whole("mouse", "double_click")) { lit = !lit; last = 0; }
        else last = e->time;
        gtk_widget_queue_draw(test);
    }
    void draw(cairo_t *cr)
    {
        int W = gtk_widget_get_allocated_width(test), H = gtk_widget_get_allocated_height(test);
        rounded(cr, .5, .5, W - 1, H - 1, 5); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, .6, .6, .63); cairo_set_line_width(cr, 1); cairo_stroke(cr);
        auto im = own(gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), lit ? "cheetah-finder" : "cheetah", 40, GTK_ICON_LOOKUP_FORCE_SIZE, nullptr));
        if (im.p) { gdk_cairo_set_source_pixbuf(cr, im, 10, 7); cairo_paint(cr); }
        auto lay = own(gtk_widget_create_pango_layout(w, lit ? "Meow!" : "Double-click here"));
        cairo_set_source_rgb(cr, .2, .2, .2); cairo_move_to(cr, 62, H / 2. - 9); pango_cairo_show_layout(cr, lay);
    }
};

struct Sound : Pane {
    struct Side { GtkWidget *dev, *vol, *mute; Vec<std::pair<Str, Str>> shown; } side[2];
    Keep<Audio> a;
    bool own_change = false;

    void build() override
    {
        a = new Audio; a->start();
        if (!a->ok) { add(label("Sound settings need the package pulseaudio-utils.", "", { .x = .5 }), false, 20); return; }
        for (int src = 0; src < 2; src++) {
            Side &s = side[src];
            s.dev = gtk_combo_box_text_new(); s.vol = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1); s.mute = gtk_check_button_new_with_label("Mute");
            gtk_scale_set_draw_value(GTK_SCALE(s.vol), false); size(s.vol, 230, -1);
            on(s.dev, "changed", [this, src] { Str id = combo_id(side[src].dev); if (!own_change && !id.empty()) a->choose(id, src); });
            on(s.vol, "value-changed", [this, src] { if (!own_change) a->set((int)gtk_range_get_value(GTK_RANGE(side[src].vol)), src); });
            on(s.mute, "toggled", [this, src] { if (!own_change) a->mute(active(side[src].mute), src); });
            Str title = src ? "Input" : "Output";
            form(); row((title + " device:").c_str(), { s.dev }); row((title + " volume:").c_str(), { themed_icon(!src ? "audio-volume-low-symbolic" : "audio-input-microphone-symbolic", 16), s.vol, s.mute }); line();
        }
        form(); row("Alerts:", { vbox({ check("sound", "event_sounds", "Play sounds for alerts and actions"), check("sound", "volume_feedback", "Play a sound when the volume keys are pressed"), check("menubar", "volume", "Show volume in the menu bar") }, { .spacing = 4 }) });
        Kids k{ nullptr, button("Test the Speakers", [] { test(); }) };
        if (!which("pavucontrol").empty()) k.push_back(button("More…", [] { spawn({ "pavucontrol" }); }));
        k.push_back(nullptr);
        add(hbox(k));
        a->heard = [this] { heard(); };
        heard();
    }
    static void test()
    {
        for (auto &c : Vec<Strs>{ { "canberra-gtk-play", "-i", "audio-volume-change" }, { "paplay", "/usr/share/sounds/freedesktop/stereo/complete.oga" }, { "speaker-test", "-t", "wav", "-c", "2", "-l", "1" } })
            if (!which(c[0]).empty()) { spawn(c); return; }
    }
    void heard()
    {
        own_change = true;
        for (int src = 0; src < 2; src++) {
            Side &s = side[src];
            auto &rows = src ? a->sources : a->sinks;
            if (rows != s.shown) { s.shown = rows; combo_clear(s.dev); for (auto &[k, t] : rows) combo_add(s.dev, k, t); }
            set_id(s.dev, src ? a->standard_source : a->standard_sink); set_active(s.mute, src ? a->input_muted : a->muted);
            int v = src ? a->input_volume : a->volume;
            if (std::abs(gtk_range_get_value(GTK_RANGE(s.vol)) - v) >= 1) gtk_range_set_value(GTK_RANGE(s.vol), v);
            for (auto *x : { s.dev, s.vol, s.mute }) sensitive(x, !rows.empty());
        }
        own_change = false;
    }
    void closed() override { a->close(); }
};

Infos hardware_panes()
{
    return { { "displays", "Displays", "pref-displays", "night light warm colours evening blue monitor screen resolution rotation brightness mirror refresh size scale scaling hidpi retina larger every display second", make<Displays> },
             { "energy", "Energy Saver", "pref-energy", "power button sleep battery lid suspend shut down display", make<Energy> },
             { "keyboard", "Keyboard", "pref-keyboard", "layout repeat caps lock language input num lock", make<Keyboard> },
             { "mouse", "Mouse", "pref-mouse", "trackpad touchpad pointer speed double click scroll natural tap", make<Mouse> },
             { "sound", "Sound", "pref-sound", "volume speaker microphone output input alert", make<Sound> } };
}
}
