/* Quick Look: press Space on a file to see what is in it without opening a program.  As cheetah/finder/quicklook.py.
 *
 * The panel never takes the keyboard from the Finder window it belongs to, so the arrow keys go on choosing files there
 * and the panel follows.  Only in full screen does it have the keyboard itself; it then hands on the keys it has no use for. */
#include "quicklook.h"
#include "finder.h"
#include "movie.h"
#include "peek.h"
#include "textcode.h"
#include "viewer.h"

#include <dirent.h>
#include <fcntl.h>
#include <gtksourceview/gtksource.h>
#include <sys/stat.h>
#include <unistd.h>

namespace finder {
constexpr int MARGIN = 14, TITLE = 28, EDGE = 8;            // shadow, title bar, and the dark rim around the content
constexpr int TEXT_LIMIT = 400000;
static const char *CSS = R"(
.quicklook, .quicklook label { color: #f2f2f4; text-shadow: none; }
.quicklook .dim-label { color: #b4b6bc; }
.quicklook button:not(.hud) label { color: #111; }
.quicklook .hud { min-height: 18px; min-width: 16px; padding: 0 7px; margin: 0; color: #f2f2f4; text-shadow: none; box-shadow: none; border: 1px solid rgba(255,255,255,.28); border-radius: 10px;
  background-color: rgba(255,255,255,.10); background-image: none; }
.quicklook .hud label { font-size: 8.5pt; }
.quicklook .hud:hover { background-color: rgba(255,255,255,.24); }
.quicklook .hud:active { background-color: rgba(255,255,255,.42); }
.quicklook .hud:disabled, .quicklook .hud:disabled label { color: rgba(255,255,255,.35); }
.quicklook textview, .quicklook textview text { background-color: #fff; color: #111; }
.quicklook textview.code { font-family: Monaco, "DejaVu Sans Mono", monospace; font-size: 9pt; }
)";

static int arrow(guint k) { return k == GDK_KEY_Left || k == GDK_KEY_KP_Left ? -1 : k == GDK_KEY_Right || k == GDK_KEY_KP_Right ? 1 : 0; }

/* LibreOffice's command, if it is installed. Apache OpenOffice has one of the same name, but opens windows when asked to convert. */
static Str libreoffice()
{
    for (auto *n : { "libreoffice", "soffice" }) if (Str p = which(n); !p.empty() && has(lower(real_path(p)), "libreoffice")) return p;
    return "";
}

static GtkWidget *hud(const char *text, std::function<void()> fn, const char *tip = nullptr)
{
    GtkWidget *b = mk(GTK_TYPE_BUTTON, { { "label", text }, { "can-focus", false }, { "tooltip-text", tip }, { "valign", GTK_ALIGN_CENTER } });
    style(b, "hud");
    on(b, "clicked", [fn = std::move(fn)] { fn(); });
    return b;
}

/* A picture or a PDF document, drawn by what Preview uses. */
struct Paper : Obj {
    GtkWidget *w = mk(GTK_TYPE_DRAWING_AREA, { { "hexpand", true }, { "vexpand", true } });
    Keep<viewer::Doc> doc;
    guint timer = 0;
    bool gone = false;
    explicit Paper(viewer::Doc *d) : doc(d)
    {
        Keep<Paper> me(this);
        on(w, "draw", [me](GtkWidget *, cairo_t *cr) { me->draw(cr); return true; });
        if (d->pdf()) on(w, "size-allocate", [me](GtkWidget *, GdkRectangle *a) {
            int now, h = (int)(me->doc->size.h * (a->width - 24) / ((viewer::Pdf *)me->doc.p)->width) + 24;
            gtk_widget_get_size_request(me->w, nullptr, &now);
            if (h != now) idle([me, h] { if (!me->gone) gtk_widget_set_size_request(me->w, -1, h); });
        });
        else if (d->anim) timer = after(((viewer::Picture *)d)->delay(), [this] { frame(); });
        on(w, "destroy", [me] { stop(me->timer); me->gone = true; });
    }
    double zoom()
    {
        double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
        if (doc->pdf()) return (W - 24) / ((viewer::Pdf *)doc.p)->width;
        return std::min({ ((viewer::Picture *)doc.p)->svg ? 8. : 1., W / doc->size.w, H / doc->size.h });
    }
    void draw(cairo_t *cr)
    {
        double z = zoom();
        auto s = doc->size;
        if (doc->pdf()) { cairo_set_source_rgb(cr, .36, .37, .39); cairo_paint(cr); cairo_translate(cr, 12, 12); }
        else {
            cairo_translate(cr, nearest((gtk_widget_get_allocated_width(w) - s.w * z) / 2), nearest((gtk_widget_get_allocated_height(w) - s.h * z) / 2));
            if (gdk_pixbuf_get_has_alpha(doc->pb)) { cairo_rectangle(cr, 0, 0, s.w * z, s.h * z); cairo_set_source_rgb(cr, .93, .93, .94); cairo_fill(cr); }         // a transparent picture lies on a light ground
        }
        doc->paint(cr, 1, z, [me = Keep<Paper>(this)] { if (!me->gone) gtk_widget_queue_draw(me->w); });
    }
    void frame()
    {
        auto *p = (viewer::Picture *)doc.p;
        p->next(); gtk_widget_queue_draw(w);
        timer = after(p->delay(), [this] { frame(); });
    }
};

struct Panel;

/* A song or a movie with its controls. It starts by itself and stops with the panel. */
struct Film : Obj, Holder {
    Panel *panel;
    One item;
    GtkWidget *w = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6), *pic, *name, *sub, *song, *b;
    std::unique_ptr<Screen> screen;
    std::unique_ptr<Timeline> line;
    guint timer = 0;
    bool shaped = false, gone = false;
    Film(Panel *panel, Thing *item, const Str &path);
    bool closed() override { return gone; }
    void toggle();
    void label_button();
    void told(const Str &what, const media::News &n);
    void cover(const Str &data);
};

struct Panel : QuickLook {
    Finder *app;
    Finding *host = nullptr;
    List items;
    int at = 0;
    std::atomic<int> token{0};
    guint timer = 0;
    bool full = false, moved = false;
    Str tmp, uri;                                           // uri: of what is shown, "" for nothing
    Ref<GSubprocess> job;
    GtkWidget *body = nullptr, *prev, *next, *name, *open_btn, *bar, *holder, *grip, *frame;
    std::pair<double, double> want{ 420, 260 };
    std::optional<std::pair<double, double>> middle;

    explicit Panel(Finder *a) : app(a)
    {
        adopt(GTK_WINDOW(mk(GTK_TYPE_WINDOW, { { "title", "Quick Look" }, { "decorated", false }, { "type-hint", GDK_WINDOW_TYPE_HINT_UTILITY }, { "skip-taskbar-hint", true }, { "skip-pager-hint", true } })));
        css(CSS);
        gtk_window_set_accept_focus(w, false);
        style(widget(), "quicklook");
        see_through(widget(), [this](cairo_t *cr) { glass(cr); });
        GtkWidget *x = hud("✕", [this] { close_panel(); }, "Close");
        prev = hud("◀", [this] { step(-1); }, "Previous"); next = hud("▶", [this] { step(1); }, "Next");
        name = label("", "aqua-strong", { .x = .5, .ellipsize = PANGO_ELLIPSIZE_MIDDLE });
        open_btn = hud("Open", [this] { open_item(); });
        GtkWidget *row = hbox({ x, prev, next, X(name), open_btn, hud("⤢", [this] { toggle_full(); }, "Full screen") }, { .spacing = 5 });
        gtk_widget_set_size_request(row, -1, TITLE); gtk_widget_set_margin_start(row, 8); gtk_widget_set_margin_end(row, 8);
        bar = mk(GTK_TYPE_EVENT_BOX, { { "visible-window", false }, { "above-child", false } }); gtk_container_add(GTK_CONTAINER(bar), row);
        on(bar, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return pressed(e); });
        holder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        grip = mk(GTK_TYPE_DRAWING_AREA, { { "halign", GTK_ALIGN_END }, { "valign", GTK_ALIGN_END } }); gtk_widget_set_size_request(grip, 13, 13); gtk_widget_add_events(grip, GDK_BUTTON_PRESS_MASK);
        on(grip, "draw", [](GtkWidget *, cairo_t *cr) {
            cairo_set_source_rgba(cr, 1, 1, 1, .45); cairo_set_line_width(cr, 1);
            for (int k : { 3, 6, 9 }) { cairo_move_to(cr, 11.5, k + .5); cairo_line_to(cr, k + .5, 11.5); cairo_stroke(cr); }
        });
        on(grip, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { moved = true; gtk_window_begin_resize_drag(w, GDK_WINDOW_EDGE_SOUTH_EAST, 1, (int)e->x_root, (int)e->y_root, e->time); return true; });
        frame = gtk_overlay_new(); gtk_container_add(GTK_CONTAINER(frame), vbox({ bar, X(holder) }, { .spacing = 0 })); gtk_overlay_add_overlay(GTK_OVERLAY(frame), grip);
        gtk_container_add(GTK_CONTAINER(w), frame); margins();
        on(w, "delete-event", [this] { close_panel(); return true; }); on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return key(e); });
        on(w, "window-state-event", [this](GtkWidget *, GdkEventWindowState *e) { state(e); return false; });
    }
    Finding *of() const override { return host; }
    bool visible() { return gtk_widget_get_visible(widget()); }

    /* --- the frame */
    void margins()
    {
        int m = full ? 0 : MARGIN, e = full ? 0 : EDGE;
        gtk_widget_set_margin_start(frame, m); gtk_widget_set_margin_end(frame, m); gtk_widget_set_margin_top(frame, m); gtk_widget_set_margin_bottom(frame, m);
        gtk_widget_set_margin_start(holder, e); gtk_widget_set_margin_end(holder, e); gtk_widget_set_margin_bottom(holder, e);
        gtk_widget_set_visible(grip, !full);
    }
    void glass(cairo_t *cr)
    {
        double W = gtk_widget_get_allocated_width(widget()), H = gtk_widget_get_allocated_height(widget()), m = MARGIN;
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        if (full) { cairo_set_source_rgb(cr, .05, .05, .06); cairo_paint(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER); return; }
        cairo_set_source_rgba(cr, 0, 0, 0, 0); cairo_paint(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        for (int k = 0; k < 10; k++) { rounded(cr, m - k, m + 3 - k, W - 2 * m + 2 * k, H - 2 * m + 2 * k, 8 + k); cairo_set_source_rgba(cr, 0, 0, 0, .035); cairo_fill(cr); }
        rounded(cr, m + .5, m + .5, W - 2 * m - 1, H - 2 * m - 1, 8);
        Gradient(0, m, 0, m + TITLE).stop(0, .30, .31, .33, .92).stop(1, .13, .13, .145, .92).use(cr);
        cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 1, 1, 1, .28); cairo_set_line_width(cr, 1); cairo_stroke(cr);
    }
    bool pressed(GdkEventButton *e)
    {
        if (e->button != 1) return false;
        if (e->type == GDK_2BUTTON_PRESS) toggle_full();
        else if (e->type == GDK_BUTTON_PRESS && !full) { moved = true; gtk_window_begin_move_drag(w, 1, (int)e->x_root, (int)e->y_root, e->time); }
        return true;
    }
    GdkRectangle area()                                     // The part of the screen the panel may use.
    {
        GdkDisplay *d = gdk_display_get_default();
        Win *x = visible() ? (Win *)this : host;
        GdkWindow *g = x ? gtk_widget_get_window(x->widget()) : nullptr;
        GdkMonitor *m = g && !(x == host && host->is_desktop()) ? gdk_display_get_monitor_at_window(d, g) : gdk_display_get_primary_monitor(d);
        GdkRectangle r;
        gdk_monitor_get_workarea(m ? m : gdk_display_get_monitor(d, 0), &r);
        return r;
    }
    std::pair<double, double> room() { auto a = area(); return { (int)(a.width * .8), (int)(a.height * .86) - TITLE - EDGE }; }
    void fit(double width, double height)                   // Give the content that size, keeping the middle of the panel where it is.
    {
        want = { width, height };
        if (full) return;
        auto a = area();
        int W = std::min((int)width + 2 * (EDGE + MARGIN), a.width), H = std::min((int)height + TITLE + EDGE + 2 * MARGIN, a.height);
        if (moved) { int x, y, ow, oh; gtk_window_get_position(w, &x, &y); gtk_window_get_size(w, &ow, &oh); middle = { x + ow / 2., y + oh / 2. }; moved = false; }
        auto [cx, cy] = middle.value_or(std::pair(a.x + a.width / 2., a.y + a.height / 2.));
        gtk_window_resize(w, W, H);
        gtk_window_move(w, (int)std::max((double)a.x, std::min(cx - W / 2., (double)a.x + a.width - W)), (int)std::max((double)a.y, std::min(cy - H / 2., (double)a.y + a.height - H)));
    }
    void toggle_full()
    {
        if (full) gtk_window_unfullscreen(w);
        else { gtk_window_set_accept_focus(w, true); gtk_window_fullscreen(w); gtk_window_present_with_time(w, gtk_get_current_event_time()); }
    }
    void state(GdkEventWindowState *e)
    {
        bool now = e->new_window_state & GDK_WINDOW_STATE_FULLSCREEN;
        if (now == full) return;
        full = now; margins(); gtk_widget_queue_draw(widget());
        if (now) return;
        gtk_window_set_accept_focus(w, false);
        if (host && visible()) { gtk_window_present_with_time(host->w, gtk_get_current_event_time()); idle([this] { fit(want.first, want.second); }); }
    }

    /* --- opening and closing */
    void toggle(Finding *h) override { if (visible()) close_panel(); else look_at(h, h->items()); }
    void look_at(Finding *h, const List &its)
    {
        if (its.empty()) return;
        if (host != h) { host = h; gtk_window_set_transient_for(w, h->is_desktop() ? nullptr : h->w); gtk_window_set_keep_above(w, h->is_desktop()); }
        items = its; at = 0; uri.clear();
        bool first = !visible();
        show_item(first ? 0 : 70);                          // holding an arrow key down passes over files without reading them all
        if (first) { middle = {}; moved = false; gtk_widget_show_all(widget()); gtk_widget_set_visible(grip, !full); fit(want.first, want.second); }        // window managers like to choose the place themselves
    }
    void follow(Finding *h) override                        // The selection has changed.
    {
        if (!visible()) return;
        List its = h->items();
        if (!its.empty() && !std::equal(its.begin(), its.end(), items.begin(), items.end(), [](auto &a, auto &b) { return a->uri == b->uri; })) look_at(h, its);
    }
    void close_panel()
    {
        drop_all();
        gtk_widget_hide(widget());
        if (full) { gtk_window_unfullscreen(w); full = false; margins(); gtk_window_set_accept_focus(w, false); }
        if (!tmp.empty()) { remove_tree(tmp); tmp.clear(); }
        host = nullptr; items.clear(); uri.clear();
    }
    void host_gone(Finding *h) override { if (host == h) close_panel(); }
    void step(int by) { if (int n = (int)items.size(); n > 1) { at = (at + by + n) % n; uri.clear(); show_item(0); } }
    void open_item()
    {
        Keep<Finding> h(host);
        One i = items[at];
        close_panel(); h->open_items({ i });
    }
    bool key(GdkEventKey *e) override                       // True if the key was meant for the panel.
    {
        guint k = e->keyval;
        if (!visible() || e->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK)) return false;
        if (k == GDK_KEY_space || (k == GDK_KEY_Escape && !full)) { close_panel(); return true; }
        if (k == GDK_KEY_Escape) { toggle_full(); return true; }
        if (arrow(k) && items.size() > 1) { step(arrow(k)); return true; }
        if (!full || !host) return false;
        if (k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) { open_item(); return true; }
        GtkWidget *f = gtk_window_get_focus(host->w);
        if (f && (arrow(k) || k == GDK_KEY_Up || k == GDK_KEY_Down || k == GDK_KEY_Home || k == GDK_KEY_End)) gtk_widget_event(f, (GdkEvent *)e);
        return true;
    }

    /* --- the contents */
    void end_job() { if (job) { g_subprocess_force_exit(job); job = {}; } }
    void drop_all()                                         // Forget what is shown, and stop whatever is still being made ready.
    {
        token++;
        stop(timer); end_job();
        if (body) gtk_widget_destroy(std::exchange(body, nullptr));
    }
    void put(GtkWidget *x, std::pair<double, double> size)
    {
        if (body) gtk_widget_destroy(std::exchange(body, nullptr));
        body = x;
        pack(holder, x, true); gtk_widget_show_all(x);
        fit(size.first, size.second);
    }
    void show_item(int wait)
    {
        One i = items[at];
        if (i->uri == uri) return;
        uri = i->uri;
        bool many = items.size() > 1;
        set_label(name, i->name + (many ? fmt("   (%d of %d)", at + 1, items.size()) : ""));
        for (auto *b : { prev, next }) { gtk_widget_set_no_show_all(b, !many); gtk_widget_set_visible(b, many); }
        auto a = !i->ctype.empty() && !i->is_dir && !i->app ? own(g_app_info_get_default_for_type(i->ctype.c_str(), false)) : Ref<GAppInfo>();
        gtk_button_set_label(GTK_BUTTON(open_btn), a ? (Str("Open with ") + g_app_info_get_name(a)).c_str() : "Open");
        gtk_widget_set_sensitive(open_btn, model::scheme(i->uri) != "trash");
        token++;
        stop(timer); end_job();
        auto go = [this, i] {
            timer = 0;
            Str what = kind_of(i), p = local_path(i);
            try {
                if (what == "folder") show_folder(i, p); else if (what == "archive") plain(i, "", archive_peek(p, 220)); else if (what == "picture") show_picture(i, p); else if (what == "pdf") show_pdf(i, p);
                else if (what == "office") show_office(i, p); else if (what == "media") put((new Film(this, i, p))->w, { 420, 300 }); else if (what == "text") show_text(i, p);
                else plain(i, i->broken ? "The original cannot be found." : "");
            } catch (const Trouble &e) { plain(i, e.what()); }
        };
        if (wait) timer = after(wait, go); else go();
    }

    /* Do the slow part on a thread; forget the result if another file is shown by then. */
    template <class Work, class Done> void later(Work work, Done done, const One &i)
    {
        using Got = decltype(work());
        thread([this, now = token.load(), work = std::move(work), done = std::move(done), i]() mutable {
            auto got = std::make_shared<std::optional<Got>>();
            Str err;
            try { *got = work(); } catch (const std::exception &e) { err = *e.what() ? e.what() : "Error"; }         // whatever is wrong with the file, say so in the panel
            idle([this, now, got, err, done = std::move(done), i = std::move(i)] { if (now != token) return; if (*got) done(**got); else plain(i, err); });
        });
    }

    struct Shot : Obj { Ref<GtkWidget> pic; One i; Panel *panel; bool gone = false; void paint() { if (gone) return; if (auto pb = images::thumbnail(i, 256, [me = Keep<Shot>(this)] { me->paint(); })) gtk_image_set_from_pixbuf(GTK_IMAGE(pic.p), pb); else gtk_image_set_from_surface(GTK_IMAGE(pic.p), images::icon_surface(i->icon, 128, gtk_widget_get_scale_factor(panel->widget()))); } };

    GtkWidget *plain(const One &i, const Str &note = "", GtkWidget *extra = nullptr)           // Icon, name, kind, size and date: for whatever cannot be shown itself.
    {
        GtkWidget *pic = mk(GTK_TYPE_IMAGE, { { "valign", GTK_ALIGN_CENTER } });
        Keep<Shot> shot(new Shot);
        shot->pic = Ref<GtkWidget>(pic); shot->i = i; shot->panel = this;
        on(pic, "destroy", [shot] { shot->gone = true; });
        shot->paint();
        GtkWidget *size = label(i->size >= 0 ? i->size_text() : "", "aqua-small dim-label", { .x = 0 }), *first = label(i->name, "aqua-strong", { .x = 0, .wrap = true, .max = 30 });
        gtk_label_set_line_wrap_mode(GTK_LABEL(first), PANGO_WRAP_WORD_CHAR);
        GtkWidget *rows = vbox({ first, label(i->kind(), "aqua-small dim-label", { .x = 0 }), size }, { .spacing = 5 });
        gtk_widget_set_valign(rows, GTK_ALIGN_CENTER);
        if (i->mtime) pack(rows, label("Modified: " + i->date_text(), "aqua-small dim-label", { .x = 0 }));
        if (!note.empty()) pack(rows, label(cut(note, 0, 300), "aqua-small", { .x = 0, .wrap = true, .max = 36 }));
        if (extra) pack(rows, extra);
        put(hbox({ pic, X(rows) }, { .spacing = 22, .margin = 20 }), { 470, extra ? 330 : 250 });
        return size;
    }

    void show_folder(const One &i, const Str &p)
    {
        GtkWidget *size = plain(i);
        if (p.empty()) return;
        thread([this, now = token.load(), size, p] {
            bool ok;
            Strs names = list_dir(p, &ok);
            if (!ok) return;
            int64_t n = 0, total = 0, top = std::count_if(names.begin(), names.end(), [](auto &x) { return x[0] != '.'; });
            auto say = [&](bool more) { idle([this, now, size, t = fmt("%s, %s%s", ops::plural(top, "item"), human_size((double)total), more ? "…" : "")] { if (now == token) set_label(size, t); }); };
            say(true);
            Strs todo{ p };
            while (!todo.empty()) {
                Str d = todo.back(); todo.pop_back();
                if (DIR *dir = opendir(d.c_str())) {
                    while (dirent *e = readdir(dir)) {
                        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
                        struct stat st, to;
                        bool there = !fstatat(dirfd(dir), e->d_name, &st, AT_SYMLINK_NOFOLLOW);
                        if (there && S_ISDIR(st.st_mode)) { todo.push_back(path_join(d, e->d_name)); continue; }
                        if (there && S_ISLNK(st.st_mode) && !fstatat(dirfd(dir), e->d_name, &to, 0) && S_ISDIR(to.st_mode)) continue;
                        if (there) total += st.st_size;
                        if (++n % 3000 == 0) say(true);
                    }
                    closedir(dir);
                }
                if (now != token) return;
            }
            say(false);
        });
    }

    void show_picture(const One &i, const Str &p)
    {
        later([p] { return Keep<viewer::Picture>(new viewer::Picture(p)); }, [this](const Keep<viewer::Picture> &d) {
            double k = d->svg && std::max(d->size.w, d->size.h) < 200 ? 4 : 1;
            put((new Paper(d))->w, fitted({ d->size.w * k, d->size.h * k }, room()));
        }, i);
    }

    void show_pdf(const One &i, const Str &p)
    {
        later([p] { return Keep<viewer::Pdf>(new viewer::Pdf(p)); }, [this](const Keep<viewer::Pdf> &d) {
            auto [rw, rh] = room();
            auto [width, height] = d->sizes[0];
            double k = std::min({ 1.1, (rh - 24) / height, (rw - 40) / width });
            GtkWidget *s = scrolled((new Paper(d))->w, { .h = GTK_POLICY_NEVER, .v = d->pages == 1 ? GTK_POLICY_AUTOMATIC : GTK_POLICY_ALWAYS });
            put(s, { std::max(360., width * k + 24 + 17), std::max(240., height * k + 24) });
        }, i);
    }

    /* LibreOffice makes a PDF of it, with a profile of its own so that an open LibreOffice is not disturbed.  Without it the words alone are shown. */
    void show_office(const One &i, const Str &p)
    {
        Str exe = libreoffice();
        if (exe.empty()) { later([p] { return office_text(p); }, [this, i](const Str &t) { if (strip(t).empty()) plain(i); else put_text(t, false); }, i); return; }
        if (tmp.empty()) tmp = temp_dir("cheetah-look-");
        Str out = path_join(tmp, std::to_string(std::hash<Str>()(p)) + "-" + std::to_string(i->mtime)), pdf = path_join(out, split_ext(base_name(p)).first + ".pdf");
        if (exists(pdf)) { show_pdf(i, pdf); return; }
        plain(i, "Preparing the document…");
        job = run_async({ exe, "-env:UserInstallation=" + uri_of(path_join(tmp, "profile")), "--headless", "--norestore", "--convert-to", "pdf", "--outdir", out, p }, [this, now = token.load(), i, pdf](int, Str, Str) {
            if (now != token) return;
            job = {};
            if (exists(pdf)) show_pdf(i, pdf); else plain(i);
        });
    }

    void show_text(const One &i, const Str &p)
    {
        later([p] {
            FILE *f = fopen(p.c_str(), "rbe");
            if (!f) file_error(errno, p);
            Str b(TEXT_LIMIT + 1, 0);
            b.resize(fread(b.data(), 1, b.size(), f));
            fclose(f);
            bool more = b.size() > TEXT_LIMIT;
            if (more) { size_t n = b.rfind('\n', TEXT_LIMIT - 1); b.resize(n == Str::npos ? TEXT_LIMIT : n + 1); }             // not in the middle of a letter
            return swap_all(decode_text(b).text, ::View("\0", 1), "\ufffd") + (more ? "\n…" : "");
        }, [this, i, p](const Str &t) { put_text(t, true, gtk_source_language_manager_guess_language(gtk_source_language_manager_get_default(), base_name(p).c_str(), or_null(i->ctype))); }, i);
    }

    void put_text(const Str &text, bool code, GtkSourceLanguage *lang = nullptr)
    {
        auto buf = own(gtk_source_buffer_new(nullptr));
        gtk_source_buffer_set_style_scheme(buf, gtk_source_style_scheme_manager_get_scheme(gtk_source_style_scheme_manager_get_default(), "tango"));
        gtk_source_buffer_set_language(buf, lang); gtk_text_buffer_set_text(GTK_TEXT_BUFFER(buf.p), text.data(), (int)text.size());
        GtkWidget *v = mk(GTK_SOURCE_TYPE_VIEW, { { "buffer", buf.p }, { "editable", false }, { "cursor-visible", false }, { "left-margin", 12 }, { "right-margin", 12 }, { "top-margin", 10 }, { "bottom-margin", 10 }, { "tab-width", 4u },
                                                  { "wrap-mode", lang && g_strcmp0(gtk_source_language_get_section(lang), "Markup") ? GTK_WRAP_NONE : GTK_WRAP_WORD_CHAR } });
        if (code) style(v, "code");
        auto [rw, rh] = room();
        double lines = (double)std::count(text.begin(), text.end(), '\n') + (double)(length(text) / 90) + 1;
        put(scrolled(v), { std::min(rw, 640.), std::min(rh, std::max(220., std::min(600., lines * 16 + 40))) });
    }
};

Film::Film(Panel *p, Thing *i, const Str &path) : panel(p), item(i)
{
    if (!gst_is_initialized()) gst_init(nullptr, nullptr);
    Keep<Film> me(this);
    on(w, "destroy", [me] { if (me->gone) return; me->gone = true; stop(me->timer); me->engine->close(); idle([me] {}); });
    engine = new media::Engine([this](const Str &what, const media::News &n) { if (!gone) told(what, n); });
    screen = std::make_unique<Screen>(this); gtk_widget_set_no_show_all(screen->w, true);
    int k = gtk_widget_get_scale_factor(panel->widget());
    pic = mk(GTK_TYPE_IMAGE, { { "vexpand", true } }); gtk_image_set_from_surface(GTK_IMAGE(pic), images::icon_surface(i->icon, 128, k));
    name = label(i->name, "aqua-strong", { .x = .5, .ellipsize = PANGO_ELLIPSIZE_MIDDLE }); sub = label("", "aqua-small dim-label", { .x = .5, .ellipsize = PANGO_ELLIPSIZE_END });
    song = vbox({ name, sub }, { .spacing = 3 });
    b = hud("❚❚", [this] { toggle(); }, "Pause"); gtk_widget_set_size_request(b, 34, -1);
    line = std::make_unique<Timeline>(this);
    GtkWidget *row = hbox({ b, X(line->w) }, { .spacing = 2 }); gtk_widget_set_margin_start(row, 6);
    pack(w, screen->w, true); pack(w, pic, true); pack(w, song); pack(w, row);
    timer = after(200, [this] { line->tick(); return true; });
    engine->load(uri_of(path));
}

void Film::toggle()
{
    auto &e = *engine;
    if (e.want == "playing") e.pause();
    else if (e.want == "stopped") e.load(Str(e.uri));
    else { if (e.length && (double)e.position() >= (double)e.length - 1e8) e.seek(0); e.play(); }
    label_button();
}

void Film::label_button() { bool on = engine->want == "playing"; gtk_button_set_label(GTK_BUTTON(b), on ? "❚❚" : "▶"); gtk_widget_set_tooltip_text(b, on ? "Pause" : "Play"); }

void Film::told(const Str &what, const media::News &n)
{
    auto &e = *engine;
    if (what == "frame" && e.video) gtk_widget_queue_draw(screen->w);
    else if (what == "shape" || what == "measured") {
        if (e.video && e.shape && !shaped) {
            shaped = true;
            gtk_widget_hide(pic); gtk_widget_hide(song); gtk_widget_show(screen->w);
            auto [width, height] = fitted(*e.shape, panel->room(), { 360, 200 });
            panel->fit(width, height + 32);
        }
        gtk_widget_queue_draw(line->w);
    } else if (what == "tags") {
        auto tag = [&](const char *k) { auto i = e.tags.find(k); return i == e.tags.end() ? Str() : i->second; };
        Strs v;
        for (auto *k : { "artist", "album" }) if (Str t = tag(k); !t.empty()) v.push_back(t);
        set_label(name, tag("title").empty() ? item->name : tag("title")); set_label(sub, join(" — ", v));
    } else if (what == "cover") cover(n.text);
    else if (what == "ended") { e.pause(); label_button(); }
    else if (what == "error") panel->plain(item, "It cannot be played here: " + n.text);
}

void Film::cover(const Str &data)
{
    auto l = own(gdk_pixbuf_loader_new());
    bool ok = gdk_pixbuf_loader_write(l, (const guchar *)data.data(), data.size(), nullptr);
    ok = gdk_pixbuf_loader_close(l, nullptr) && ok;
    GdkPixbuf *pb = ok ? gdk_pixbuf_loader_get_pixbuf(l) : nullptr;
    if (!pb) return;
    int f = gtk_widget_get_scale_factor(w), pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb);
    double k = 190. * f / std::max(pw, ph);
    auto small = own(gdk_pixbuf_scale_simple(pb, std::max(1, (int)nearest(pw * k)), std::max(1, (int)nearest(ph * k)), GDK_INTERP_BILINEAR));
    gtk_image_set_from_surface(GTK_IMAGE(pic), Surface(gdk_cairo_surface_create_from_pixbuf(small, f, nullptr)));
}

QuickLook *QuickLook::make(Finder *app) { return new Panel(app); }
}
