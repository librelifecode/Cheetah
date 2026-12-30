/* Grab: pictures and movies of the screen.  As cheetah/apps/grab.py. */
#include "recorder.h"
#include "ui.h"
#include "x11.h"

#include <csignal>
#include <glib-unix.h>

static const char *USAGE =
    "cheetah-grab                    the window with every choice\n"
    "cheetah-grab --screen           save the whole screen in Pictures/screenshots\n"
    "cheetah-grab --window           save the front window\n"
    "cheetah-grab --selection        drag over a part of the screen\n"
    "cheetah-grab --copy …           put it on the clipboard instead\n"
    "cheetah-grab --delay SECONDS …\n"
    "cheetah-grab --record           the window, set to make a movie; or stop the movie being made\n"
    "cheetah-grab --record --screen  start at once (also --window and --selection)\n";

using Pixbuf = Ref<GdkPixbuf>;
struct Rect { int x = 0, y = 0, w = 0, h = 0; };

static GdkWindow *root() { return gdk_get_default_root_window(); }
static int screen_w() { return gdk_window_get_width(root()); }
static int screen_h() { return gdk_window_get_height(root()); }

/* A part of the picture, given in the screen's units; nothing if it is off the screen. */
static Pixbuf part(const Pixbuf &pb, const Rect &r)
{
    int W = screen_w(), H = screen_h();
    double k = (double)gdk_pixbuf_get_width(pb) / W;
    int x0 = std::max(0, r.x), y0 = std::max(0, r.y), x1 = std::min(W, r.x + r.w), y1 = std::min(H, r.y + r.h);
    if (x1 - x0 < 1 || y1 - y0 < 1) return nullptr;
    auto sub = own(gdk_pixbuf_new_subpixbuf(pb, (int)(x0 * k), (int)(y0 * k), (int)((x1 - x0) * k), (int)((y1 - y0) * k)));
    return own(gdk_pixbuf_copy(sub));
}

static Pixbuf screen_pixbuf(const Rect *rect = nullptr, bool pointer = false)
{
    auto pb = own(gdk_pixbuf_get_from_window(root(), 0, 0, screen_w(), screen_h()));
    double k = (double)gdk_pixbuf_get_width(pb) / screen_w();
    if (pointer) {
        auto cur = own(gdk_cursor_new_from_name(gdk_display_get_default(), "default"));
        auto img = own(cur ? gdk_cursor_get_image(cur) : nullptr);
        if (img) {
            int x, y;
            gdk_window_get_device_position(root(), gdk_seat_get_pointer(gdk_display_get_default_seat(gdk_display_get_default())), &x, &y, nullptr);
            const char *hx = gdk_pixbuf_get_option(img, "x_hot"), *hy = gdk_pixbuf_get_option(img, "y_hot");
            x = (int)(x * k) - (hx ? atoi(hx) : 0); y = (int)(y * k) - (hy ? atoi(hy) : 0);
            int a = std::max(0, x), b = std::max(0, y);
            int w = std::min(gdk_pixbuf_get_width(img) + x - a, gdk_pixbuf_get_width(pb) - a), h = std::min(gdk_pixbuf_get_height(img) + y - b, gdk_pixbuf_get_height(pb) - b);
            if (w > 0 && h > 0) gdk_pixbuf_composite(img, pb, a, b, w, h, x, y, 1, 1, GDK_INTERP_NEAREST, 255);
        }
    }
    return rect ? part(pb, *rect) : pb;
}

/* A window with its title bar, without a shadow it draws itself. */
static bool frame_rect(unsigned long xid, Rect &r)
{
    int g[4];
    if (!x11::geometry(xid, g)) return false;
    auto extents = [&](const char *name) { auto v = x11::longs(xid, name).value_or(Vec<unsigned long>()); v.resize(4); return v; };
    auto out = extents("_NET_FRAME_EXTENTS"), in = extents("_GTK_FRAME_EXTENTS");
    int e[4];                                               // left, right, top, bottom
    for (int i = 0; i < 4; i++) e[i] = (int)out[i] - (int)in[i];
    r = { g[0] - e[0], g[1] - e[2], g[2] + e[0] + e[1], g[3] + e[2] + e[3] };
    return true;
}

/* Client windows, topmost first. */
static Vec<Rect> window_rects()
{
    Vec<Rect> out;
    auto list = x11::longs(x11::root(), "_NET_CLIENT_LIST_STACKING").value_or(Vec<unsigned long>());
    unsigned long hidden = x11::atom("_NET_WM_STATE_HIDDEN");
    for (size_t i = list.size(); i--;) {
        auto st = x11::longs(list[i], "_NET_WM_STATE").value_or(Vec<unsigned long>());
        Rect r;
        if (std::find(st.begin(), st.end(), hidden) == st.end() && frame_rect(list[i], r)) out.push_back(r);
    }
    return out;
}

/* Clear the corners, where the desktop shows beside a window's rounded title. */
static Pixbuf round_top(const Pixbuf &pb, double r = 6)
{
    if (!pb) return pb;
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    Surface s(gdk_cairo_surface_create_from_pixbuf(pb, 1, nullptr)), d(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h));
    {
        Paint cr(d);
        cairo_arc(cr, r, r, r, M_PI, 1.5 * M_PI); cairo_arc(cr, w - r, r, r, 1.5 * M_PI, 2 * M_PI); cairo_line_to(cr, w, h); cairo_line_to(cr, 0, h); cairo_close_path(cr);
        cairo_set_source_surface(cr, s, 0, 0); cairo_fill(cr);
    }
    return own(gdk_pixbuf_get_from_surface(d, 0, 0, w, h));
}

/* Where the pictures go: the folder that was chosen, or screenshots in Pictures.  Movies go on the Desktop unless one was chosen. */
static Str folder_for(bool movie)
{
    Str chosen = expand_home(conf.text("grab", "folder"));
    if (!chosen.empty()) return chosen;
    if (movie) { const char *d = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP); return d ? d : home(); }
    const char *p = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    Str pics = p ? p : "";
    if (pics.empty() || real_path(pics) == real_path(home())) pics = path_join(home(), "Pictures");
    return path_join(pics, "screenshots");
}

static Str next_name(bool movie = false, const Str &end = ".png")
{
    Str folder = folder_for(movie);
    if (!make_dirs(folder)) folder = home();
    for (int n = 1;; n++) {
        Str p = path_join(folder, fmt("%s %d%s", movie ? "Movie" : "Picture", n, end));
        if (!exists(p)) return p;
    }
}

static void shutter()
{
    if (conf.flag("sound", "event_sounds") && !which("canberra-gtk-play").empty()) spawn({ "canberra-gtk-play", "-i", "camera-shutter" });
}

static void no_shadow(GtkWidget *w) { x11::set_longs(x11::xid(gtk_widget_get_window(w)), "_CHEETAH_NO_SHADOW", { 1 }); }

/* The whole screen, dimmed: drag for a part, or press Space and click a window.
 * It hands on the place, and the picture unless it was asked for a movie; a place of no size if nothing was chosen. */
struct Chooser : Obj {
    GtkWidget *w;
    std::function<void(Rect, Pixbuf)> done;
    bool movie, by_window, dragging = false, finished = false;
    double ax = 0, ay = 0, bx = 0, by = 0, px = 0, py = 0;
    Vec<Rect> wins;
    Pixbuf pb;
    Surface shot;
    int tries = 0;

    Chooser(std::function<void(Rect, Pixbuf)> d, bool window, bool film) : done(std::move(d)), movie(film), by_window(window)
    {
        hold();
        w = gtk_window_new(GTK_WINDOW_POPUP);
        wins = window_rects();
        pb = screen_pixbuf();
        shot = Surface(gdk_cairo_surface_create_from_pixbuf(pb, (int)std::lround((double)gdk_pixbuf_get_width(pb) / screen_w()), nullptr));
        gtk_window_move(GTK_WINDOW(w), 0, 0); gtk_window_resize(GTK_WINDOW(w), screen_w(), screen_h()); gtk_widget_set_app_paintable(w, true);
        gtk_widget_add_events(w, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_KEY_PRESS_MASK);
        on(w, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); });
        on(w, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { press(e); return true; });
        on(w, "button-release-event", [this] { release(); return true; });
        on(w, "motion-notify-event", [this](GtkWidget *, GdkEventMotion *e) { motion(e); return true; });
        on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { key(e->keyval); return true; });
        gtk_widget_show(w);
        no_shadow(w);
        grab();
    }

    /* A menu or shortcut may still hold the keyboard, so try for a moment. */
    bool grab()
    {
        if (finished) return false;
        auto cur = own(gdk_cursor_new_from_name(gtk_widget_get_display(w), "crosshair"));
        if (gdk_seat_grab(gdk_display_get_default_seat(gdk_display_get_default()), gtk_widget_get_window(w), GDK_SEAT_CAPABILITY_ALL, true, cur, nullptr, nullptr, nullptr) == GDK_GRAB_SUCCESS) return false;
        if (++tries > 25) { finish({}); return false; }
        if (tries == 1) after(60, [me = Keep<Chooser>(this)] { return me->grab(); });
        return tries > 1;
    }

    Rect rect() const
    {
        if (by_window) {
            for (auto &r : wins) if (r.x <= px && px < r.x + r.w && r.y <= py && py < r.y + r.h) return r;
            return {};
        }
        if (!dragging) return {};
        return { (int)std::min(ax, bx), (int)std::min(ay, by), (int)std::abs(bx - ax), (int)std::abs(by - ay) };
    }

    static void tag(cairo_t *cr, const Str &t, double x, double y)
    {
        cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL); cairo_set_font_size(cr, 12);
        cairo_text_extents_t e;
        cairo_text_extents(cr, t.c_str(), &e);
        rounded(cr, x - 7, y - 14, e.x_advance + 14, 20, 5); cairo_set_source_rgb(cr, 1, 1, .8); cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0, 0, 0, .5); cairo_set_line_width(cr, 1); cairo_stroke(cr);
        cairo_set_source_rgb(cr, 0, 0, 0); cairo_move_to(cr, x, y); cairo_show_text(cr, t.c_str());
    }

    void draw(cairo_t *cr)
    {
        cairo_set_source_surface(cr, shot, 0, 0); cairo_paint(cr);
        Rect r = rect();
        bool some = r.w || r.h;
        int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD); cairo_rectangle(cr, 0, 0, W, H);
        if (some) cairo_rectangle(cr, r.x, r.y, r.w, r.h);
        cairo_set_source_rgba(cr, 0, 0, .04, .38); cairo_fill(cr);
        if (some) {
            cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, r.x + .5, r.y + .5, r.w - 1, r.h - 1); cairo_stroke(cr);
            tag(cr, fmt("%d × %d", r.w, r.h), std::min(r.x + r.w + 6, W - 90), std::min(r.y + r.h + 18, H - 8));
        } else tag(cr, by_window ? "Click a window. Space selects a part instead." : "Drag over what you want. Space selects a window, Escape cancels.", W / 2.0 - 190, 60);
    }

    void press(GdkEventButton *e)
    {
        if (e->button != 1) { finish({}); return; }
        if (!by_window) { dragging = true; ax = bx = e->x; ay = by = e->y; }
    }

    void motion(GdkEventMotion *e)
    {
        if (dragging && (e->state & GDK_BUTTON1_MASK)) { bx = e->x; by = e->y; }
        px = e->x; py = e->y; gtk_widget_queue_draw(w);
    }

    void release()
    {
        Rect r = rect();
        if (r.w >= 3 && r.h >= 3) finish(r);
        else { dragging = false; gtk_widget_queue_draw(w); }
    }

    void key(guint k)
    {
        if (k == GDK_KEY_Escape) finish({});
        else if (k == GDK_KEY_space) { by_window = !by_window; dragging = false; gtk_widget_queue_draw(w); }
    }

    void finish(Rect r)
    {
        if (finished) return;
        finished = true;
        gdk_seat_ungrab(gdk_display_get_default_seat(gdk_display_get_default()));
        gtk_widget_hide(w);
        Pixbuf cutout;
        if (!movie && r.w) { cutout = part(pb, r); if (by_window) cutout = round_top(cutout); }
        gtk_widget_destroy(w);
        done(r, cutout);
        idle([this] { drop(); });
    }
};

struct Shot : Window {                                      // an untitled picture waiting to be saved
    Pixbuf pb;

    Shot(App *a, Pixbuf p) : Window(a, "Untitled", 0, 0, false, false), pb(std::move(p))
    {
        int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
        double k = std::min({ 1.0, 640.0 / w, 420.0 / h });
        auto small = own(gdk_pixbuf_scale_simple(pb, std::max(1, (int)(w * k)), std::max(1, (int)(h * k)), GDK_INTERP_BILINEAR));
        GtkWidget *im = gtk_image_new_from_pixbuf(small);
        margins(im, 12, 12, 12, -1);
        pack(box, im, true);
        pack(box, hbox({ label(fmt("%d × %d pixels", w, h), "aqua-small"), nullptr, button("Copy", [this] { act_copy(); }), button("Save…", [this] { act_save(); }, true) }, { .margin = 12 }));
        act("save", [this] { act_save(); });
        show_all();
        set_modified(true);                                 // closing it asks first
    }

    void act_copy() override
    {
        auto *c = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
        gtk_clipboard_set_image(c, pb); gtk_clipboard_store(c);
    }

    void act_save()
    {
        Str n = next_name();
        file_dialog(this, { .save = true, .folder = dir_name(n), .name = base_name(n) }, [me = Keep<Shot>(this)](Str p) {
            if (split_ext(p).second.empty()) p += ".png";
            Str end = lower(split_ext(p).second);
            Err e;
            gdk_pixbuf_savev(me->pb, p.c_str(), end == ".jpg" || end == ".jpeg" ? "jpeg" : "png", nullptr, nullptr, &e);
            if (e) { alert(me.p, "The picture could not be saved.", e.text()); return; }
            me->set_modified(false); me->destroy();
        });
    }

    bool on_close() override
    {
        quit_pending = false;
        if (!modified) return false;
        quit_pending = true;
        alert(this, "Do you want to save this picture?", "", { .buttons = { "Don't Save", "Cancel", "Save" } }, [me = Keep<Shot>(this)](Str b) {
            me->quit_pending = false;
            if (b == "Don't Save") me->destroy();
            else if (b == "Save") me->act_save();
        });
        return true;
    }
};

/* A thin red line around the part of the screen that is being recorded.  Clicks go through it. */
static GtkWidget *outline(const Rect &r)
{
    const int b = 3;
    GtkWidget *w = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_widget_set_app_paintable(w, true); gtk_window_move(GTK_WINDOW(w), r.x - b, r.y - b); gtk_window_resize(GTK_WINDOW(w), r.w + 2 * b, r.h + 2 * b);
    on(w, "draw", [](GtkWidget *, cairo_t *cr) { cairo_set_source_rgb(cr, .87, .13, .10); cairo_paint(cr); return true; });
    gtk_widget_realize(w);
    cairo_rectangle_int_t all = { 0, 0, r.w + 2 * b, r.h + 2 * b }, in = { b, b, r.w, r.h };
    cairo_region_t *ring = cairo_region_create_rectangle(&all), *none = cairo_region_create();
    cairo_region_subtract_rectangle(ring, &in);
    gdk_window_shape_combine_region(gtk_widget_get_window(w), ring, 0, 0); gdk_window_input_shape_combine_region(gtk_widget_get_window(w), none, 0, 0);
    cairo_region_destroy(ring); cairo_region_destroy(none);
    no_shadow(w);
    gtk_widget_show(w);
    return w;
}

struct Panel;

struct Grab : App {
    Keep<recorder::Recorder> recording;

    Grab() { ident = "org.cheetah.Grab"; name = "Grab"; icon = "cheetah-grab"; blurb = "Takes pictures and movies of the screen."; help_topic = "apps"; create(G_APPLICATION_HANDLES_COMMAND_LINE | G_APPLICATION_NON_UNIQUE); }

    void keep_running() { g_application_hold(G_APPLICATION(app)); }
    void let_go() { g_application_release(G_APPLICATION(app)); }

    Items menus() override
    {
        return { { "File", Items{ { "Close", "win.close", "<Primary>w" }, { "Save…", "win.save", "<Primary>s" } } }, { "Edit", Items{ { "Copy", "win.copy", "<Primary>c" } } },
                 { "Capture", Items{ { "Selection", "app.take::selection", "<Primary><Shift>a" }, { "Window", "app.take::window", "<Primary><Shift>w" }, { "Screen", "app.take::screen", "<Primary>z" }, { "Timed Screen", "app.take::timed", "<Primary><Shift>z" }, nullptr,
                                     { "Record Selection", "app.film::selection" }, { "Record Window", "app.film::window" }, { "Record Screen", "app.film::screen" }, { "Stop Recording", "app.stop", "<Primary><Shift>s" } } } };
    }

    void actions() override
    {
        act_param("take", [this](Str kind) { take_(kind); });
        act_param("film", [this](Str kind) { film(kind); });
        act("stop", [this] { stop_recording(); });
    }

    Vec<Keep<Window>> panels();
    void stop_recording() { if (recording) recording->stop(); }

    void film(const Str &kind)
    {
        auto ps = panels();
        for (auto &w : ps) gtk_widget_hide(w->widget());
        keep_running();
        after(350, [this, kind, ps] { record(kind, 0, [this, ps](bool ok) { for (auto &w : ps) { if (ok) w->destroy(); else w->show_all(); } let_go(); }); });
    }

    /* Choose the place, wait, and record it.  begun(false) if it came to nothing. */
    void record(const Str &kind, double delay, std::function<void(bool)> begun)
    {
        if (recording) { begun(false); return; }
        auto place = [this, delay, begun](Rect r) {
            int k = gdk_window_get_scale_factor(root());                        // GStreamer counts the screen's own pixels
            double at[4] = { (double)r.x * k, (double)r.y * k, (double)r.w * k, (double)r.h * k };
            if (!r.w || !recorder::even(at, screen_w() * k, screen_h() * k)) { begun(false); return; }
            std::array<double, 4> px{ at[0], at[1], at[2], at[3] };
            after(std::max(120, (int)(delay * 1000)), [this, px, begun] { start(px.data(), begun); });
        };
        if (kind == "screen") place({ 0, 0, screen_w(), screen_h() });
        else new Chooser([place](Rect r, Pixbuf) { place(r); }, kind == "window", true);
    }

    void start(const double *r, const std::function<void(bool)> &begun)
    {
        int k = gdk_window_get_scale_factor(root());
        GtkWidget *line = r[2] < screen_w() - 1 || r[3] < screen_h() - 1 ? outline({ (int)r[0] / k, (int)r[1] / k, (int)r[2] / k, (int)r[3] / k }) : nullptr;
        try {
            auto f = recorder::pick_format();
            auto done = [this, line](Str path, Str error) {
                recording = {};
                if (line) gtk_widget_destroy(line);
                if (!error.empty()) alert(nullptr, "The recording was stopped.", error, {}, [this](Str) { let_go(); });
                else { tell(path, false); let_go(); }
            };
            recording = new recorder::Recorder(next_name(true, f.end), r, conf.flag("grab", "pointer"), f, conf.text("grab", "sound"), done);
        } catch (const Trouble &e) {
            if (line) gtk_widget_destroy(line);
            begun(false); alert(nullptr, "The screen cannot be recorded.", e.what()); return;
        }
        keep_running(); begun(true);
    }

    void capture(const Str &kind, std::function<void(Pixbuf)> done, bool pointer = false)
    {
        if (kind == "screen") done(screen_pixbuf(nullptr, pointer));
        else new Chooser([done](Rect, Pixbuf pb) { done(pb); }, kind == "window", false);
    }

    void take_(const Str &kind)
    {
        for (auto &w : panels()) gtk_widget_hide(w->widget());
        keep_running();
        auto got = [this](Pixbuf pb) {
            if (pb) { shutter(); (new Shot(this, pb))->present(); }
            for (auto &w : panels()) { if (pb) w->destroy(); else w->show_all(); }
            let_go();
        };
        if (kind == "timed") after_s(10, [this, got] { capture("screen", got, true); });        // time to open a menu
        else after(350, [this, kind, got] { capture(kind, got); });
    }

    int command_line(GApplicationCommandLine *, const Strs &a) override;
    void keep(const Pixbuf &pb, bool copy);
    void tell(const Str &path, bool picture = true);
};

struct Panel : Window {
    Grab *grab;
    GtkWidget *delay, *kind, *movie, *picture, *sound, *sound_label, *ok, *note;

    static GtkWidget *combo(const Vec<std::pair<Str, Str>> &rows)
    {
        GtkWidget *c = gtk_combo_box_text_new();
        for (auto &[k, t] : rows) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), k.c_str(), t.c_str());
        gtk_combo_box_set_active(GTK_COMBO_BOX(c), 0);
        return c;
    }
    static Str chosen(GtkWidget *c) { const char *i = gtk_combo_box_get_active_id(GTK_COMBO_BOX(c)); return i ? i : ""; }

    Panel(Grab *a, bool film = false) : Window(a, "Grab", 0, 0, false), grab(a)
    {
        delay = combo({ { "0", "Now" }, { "3", "In 3 seconds" }, { "5", "In 5 seconds" }, { "10", "In 10 seconds" } });
        GtkWidget *ptr = gtk_check_button_new_with_label("Include the pointer");
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ptr), conf.flag("grab", "pointer"));
        on(ptr, "toggled", [](GtkToggleButton *b) { conf.set("grab", "pointer", (bool)gtk_toggle_button_get_active(b)); });
        kind = combo({ { "screen", "The whole screen" }, { "selection", "A part of the screen" }, { "window", "A window" } });
        picture = gtk_radio_button_new_with_label(nullptr, "Picture");
        movie = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(picture), "Movie");
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(movie), film);
        sound = combo(recorder::SOUNDS);
        if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(sound), conf.text("grab", "sound").c_str())) gtk_combo_box_set_active_id(GTK_COMBO_BOX(sound), "none");
        on(sound, "changed", [](GtkWidget *c) { conf.set("grab", "sound", chosen(c)); });
        ok = button("Capture", [this] { go(); }, true);
        note = label("To stop, click the red timer in the menu bar.", "aqua-small dim-label");
        GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 10 }, { "row-spacing", 10 } });
        sound_label = label("Sound:", "", { .x = 1 });
        const std::pair<GtkWidget *, GtkWidget *> rows[] = { { label("Make:", "", { .x = 1 }), hbox({ picture, movie }, { .spacing = 14 }) }, { label("Capture:", "", { .x = 1 }), kind },
                                                             { label("When:", "", { .x = 1 }), delay }, { sound_label, sound }, { nullptr, ptr }, { nullptr, note } };
        for (int n = 0; n < 6; n++) {
            if (rows[n].first) gtk_grid_attach(GTK_GRID(g), rows[n].first, 0, n, 1, 1);
            gtk_grid_attach(GTK_GRID(g), rows[n].second, 1, n, 1, 1);
        }
        on(movie, "toggled", [this] { show_kind(); });
        show_kind();
        pack(box, hbox({ themed_icon("cheetah-grab", 64), X(g) }, { .spacing = 18, .margin = 18 }), true);
        pack(box, hbox({ nullptr, button("Cancel", [this] { destroy(); }), ok }, { .margin = 14 }));
        show_all();
    }

    bool filming() const { return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(movie)); }

    void show_kind()
    {
        bool on_ = filming();
        gtk_widget_set_sensitive(sound_label, on_); gtk_widget_set_sensitive(sound, on_);
        gtk_widget_set_opacity(note, on_ ? 1 : 0); gtk_button_set_label(GTK_BUTTON(ok), on_ ? "Record" : "Capture");
    }

    void go()
    {
        Str k = chosen(kind);
        int wait = atoi(chosen(delay).c_str());
        gtk_widget_hide(widget());
        Keep<Panel> me(this);
        if (filming()) { after(350, [me, k, wait] { me->grab->record(k, wait, [me](bool ok) { if (ok) me->destroy(); else me->show_all(); }); }); return; }
        after(std::max(350, wait * 1000), [me, k] { me->grab->capture(k, [me](Pixbuf pb) { me->got(pb); }, conf.flag("grab", "pointer")); });
    }

    void got(const Pixbuf &pb)
    {
        if (!pb) { show_all(); return; }
        shutter(); (new Shot(grab, pb))->present(); destroy();
    }
};

Vec<Keep<Window>> Grab::panels()
{
    Vec<Keep<Window>> v;
    for (auto *w : own_windows()) if (dynamic_cast<Panel *>(w)) v.emplace_back(w);
    return v;
}

int Grab::command_line(GApplicationCommandLine *, const Strs &a)
{
    double delay = 0;
    for (size_t i = 0; i + 1 < a.size(); i++) if (a[i] == "--delay") delay = std::max(0.0, to_real(a[i + 1]).value_or(0));
    if (has(a, "-h") || has(a, "--help")) { fputs(USAGE, stdout); return 0; }
    Str kind;
    for (auto *k : { "screen", "window", "selection" }) if (has(a, Str("--") + k)) { kind = k; break; }
    if (has(a, "--record")) {
        if (recorder::stop_running()) return 0;
        for (int s : { SIGINT, SIGTERM })                                       // finish the file when logging out
            g_unix_signal_add(s, [](gpointer d) -> gboolean { auto *g = (Grab *)d; g->stop_recording(); if (!g->recording) g_application_quit(G_APPLICATION(g->app)); return true; }, this);
        if (kind.empty()) { (new Panel(this, true))->present(); return 0; }
        keep_running(); record(kind, delay, [this](bool) { let_go(); });
        return 0;
    }
    if (kind.empty()) { (new Panel(this))->present(); return 0; }
    keep_running();
    bool copy = has(a, "--copy");
    after((int)(std::max(.12, delay) * 1000), [this, kind, copy] {
        auto got = [this, copy](Pixbuf pb) { if (pb) keep(pb, copy); else let_go(); };
        if (kind != "window") { capture(kind, got, conf.flag("grab", "pointer")); return; }
        auto v = x11::longs(x11::root(), "_NET_ACTIVE_WINDOW");                  // the shortcut means the front window
        unsigned long active_ = v && !v->empty() ? (*v)[0] : 0;
        Rect r;
        if (active_ && active_ != x11::root() && frame_rect(active_, r)) got(round_top(screen_pixbuf(&r)));
        else got(screen_pixbuf());
    });
    return 0;
}

void Grab::keep(const Pixbuf &pb, bool copy)
{
    shutter();
    if (copy) {
        auto *c = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
        gtk_clipboard_set_image(c, pb); gtk_clipboard_set_can_store(c, nullptr, 0); gtk_clipboard_store(c);
        after_s(1, [this] { let_go(); });
        return;
    }
    Str p = next_name();
    Err e;
    gdk_pixbuf_save(pb, p.c_str(), "png", &e, "tEXt::Software", "Cheetah Grab", nullptr);
    if (e) { alert(nullptr, "The picture could not be saved.", e.text(), {}, [this](Str) { let_go(); }); return; }
    tell(p); let_go();
}

void Grab::tell(const Str &p, bool picture)
{
    Err e;
    auto bus = own(g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &e));
    if (!bus) return;
    GVariantBuilder actions_, hints;
    g_variant_builder_init(&actions_, G_VARIANT_TYPE("as"));
    g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
    if (picture) g_variant_builder_add(&hints, "{sv}", "image-path", g_variant_new_string(p.c_str()));
    Str where = fmt("Saved in “%s”.", base_name(dir_name(p)));
    GVariant *r = g_dbus_connection_call_sync(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
        g_variant_new("(susssasa{sv}i)", "Grab", 0u, "cheetah-grab", base_name(p).c_str(), where.c_str(), &actions_, &hints, 4000), nullptr, G_DBUS_CALL_FLAGS_NONE, 1000, nullptr, &e);
    if (r) g_variant_unref(r);
}

PROGRAM(Grab)
