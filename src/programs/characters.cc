/* Characters: find a character or an emoji and put it where you were typing.  As cheetah/apps/characters.py. */
#include "glyphs.h"
#include "ui.h"
#include "x11.h"

#define WNCK_I_KNOW_THIS_IS_UNSTABLE
#include <libwnck/libwnck.h>
extern "C" guint32 gdk_x11_get_server_time(GdkWindow *window);     // gdkx.h brings an Xlib Window of its own
#include <pango/pangocairo.h>
#include <unistd.h>

static const int CELL = 42;
static const char *const RECENT = "Recently Used";
static const char *const TERMINALS[] = { "terminal", "konsole", "xterm", "urxvt", "kitty", "alacritty", "wezterm", "tilix", "terminator", "foot", "ghostty" };
static int tone_now() { return std::max(0, std::min(5, conf.whole("characters", "tone"))); }

/* The glyphs, painted as they come into view; thousands of widgets would be slow. */
struct Grid {
    GtkWidget *w;
    std::function<void()> choose, insert;
    Vec<glyphs::ItemP> items;
    Strs texts;
    int sel = 0, cols = 8;
    Str empty;
    Ref<PangoLayout> layout;
    Grid(std::function<void()> choose, std::function<void()> insert, const char *font) : choose(std::move(choose)), insert(std::move(insert))
    {
        w = gtk_drawing_area_new();
        gtk_widget_set_can_focus(w, true);
        layout = own(gtk_widget_create_pango_layout(w, ""));
        PangoFontDescription *f = pango_font_description_from_string(font);
        pango_layout_set_font_description(layout, f); pango_font_description_free(f);
        gtk_widget_add_events(w, GDK_BUTTON_PRESS_MASK);
        on(w, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); });
        on(w, "size-allocate", [this](GtkWidget *, GtkAllocation *a) { fit(a->width); });
        on(w, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return click(e); });
        on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return key(e); });
    }
    void show_items(Vec<glyphs::ItemP> list, int tone, const Str &none)
    {
        items = std::move(list); empty = none; sel = 0; texts.clear();
        for (auto &i : items) texts.push_back(i->text(tone));
        fit(gtk_widget_get_allocated_width(w));
        gtk_widget_queue_draw(w);
        choose();
    }
    void fit(int width)
    {
        cols = std::max(1, width / CELL);
        int h = (int)((items.size() + cols - 1) / cols) * CELL, have;
        gtk_widget_get_size_request(w, nullptr, &have);
        if (have != h) gtk_widget_set_size_request(w, CELL * 6, h);
    }
    void draw(cairo_t *cr)
    {
        int width = gtk_widget_get_allocated_width(w);
        rgb(cr, dark() ? RGB{ .13, .13, .14 } : RGB{ 1, 1, 1 }); cairo_paint(cr);
        RGB ink_ = dark() ? RGB{ .90, .90, .92 } : RGB{ .08, .08, .1 };
        if (items.empty()) {
            auto l = own(gtk_widget_create_pango_layout(w, empty.c_str()));
            PangoFontDescription *f = pango_font_description_from_string("Sans 11");
            pango_layout_set_font_description(l, f); pango_font_description_free(f);
            int tw, th;
            pango_layout_get_pixel_size(l, &tw, &th);
            rgba(cr, ink_, .6); cairo_move_to(cr, width / 2. - tw / 2., 40); pango_cairo_show_layout(cr, l);
            return;
        }
        double x0, y0, x1, y1;
        cairo_clip_extents(cr, &x0, &y0, &x1, &y1);
        bool focus = gtk_widget_has_focus(w);
        for (int n = (int)(y0 / CELL) * cols; n < std::min((int)items.size(), ((int)(y1 / CELL) + 1) * cols); n++) {
            int x = n % cols * CELL, y = n / cols * CELL;
            if (n == sel) { rgba(cr, accent_rgb(), focus ? .9 : .4); cairo_rectangle(cr, x + 2, y + 2, CELL - 4, CELL - 4); cairo_fill(cr); }
            rgb(cr, n == sel && focus ? RGB{ 1, 1, 1 } : ink_);
            pango_layout_set_text(layout, texts[n].c_str(), -1);
            int lw, lh;
            pango_layout_get_pixel_size(layout, &lw, &lh);
            cairo_move_to(cr, x + (CELL - lw) / 2., y + (CELL - lh) / 2.);
            pango_cairo_show_layout(cr, layout);
        }
    }
    void select(int n)
    {
        if (items.empty()) return;
        sel = std::max(0, std::min(n, (int)items.size() - 1));
        GtkWidget *s = gtk_widget_get_ancestor(w, GTK_TYPE_SCROLLED_WINDOW);
        int y = sel / cols * CELL;
        gtk_adjustment_clamp_page(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(s)), y, y + CELL);
        gtk_widget_queue_draw(w);
        choose();
    }
    bool click(GdkEventButton *e)
    {
        if (e->button != 1) return false;
        gtk_widget_grab_focus(w);
        int col = (int)(e->x / CELL), n = (int)(e->y / CELL) * cols + col;
        if (col >= cols || n >= (int)items.size()) return true;
        if (e->type == GDK_BUTTON_PRESS) select(n);
        else if (e->type == GDK_2BUTTON_PRESS) insert();
        return true;
    }
    bool key(GdkEventKey *e)
    {
        guint k = e->keyval;
        if (e->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) return false;
        int step = k == GDK_KEY_Left ? -1 : k == GDK_KEY_Right ? 1 : k == GDK_KEY_Up ? -cols : k == GDK_KEY_Down ? cols : k == GDK_KEY_Page_Up ? -cols * 6 : k == GDK_KEY_Page_Down ? cols * 6 : 0;
        if (step) select(sel + step);
        else if (k == GDK_KEY_Home) select(0);
        else if (k == GDK_KEY_End) select((int)items.size());
        else if (k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) insert();
        else return false;
        return true;
    }
};

struct Picker : Window {
    glyphs::Library lib;
    std::map<Str, bool> known;
    Str cat;
    WnckWindow *target = nullptr;
    WnckScreen *screen = nullptr;
    gulong changed = 0, closed = 0;
    guint later = 0;
    GtkClipboard *board;
    Ref<PangoLayout> probe;
    GtkWidget *search, *cats, *big, *name_, *code, *status, *copy_button, *insert_button;
    std::unique_ptr<Grid> grid;

    explicit Picker(App *app) : Window(app, "Characters", 640, 470)
    {
        act("insert", [this] { insert(); }); act("find", [this] { gtk_widget_grab_focus(search); });
        act_text("tone", std::to_string(tone_now()), [this](Str v) { act_tone(v); });
        act("clear-recent", [this] { conf.set("characters", "recent", ""); if (cat == RECENT) fill(); });
        board = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
        probe = own(gtk_widget_create_pango_layout(widget(), ""));

        search = mk(GTK_TYPE_SEARCH_ENTRY, { { "placeholder-text", "Search by name or keyword" } });
        on(search, "search-changed", [this] { fill(); });
        on(search, "activate", [this] { insert(); });
        on(search, "key-press-event", [this](GtkWidget *, GdkEventKey *e) {
            if (e->keyval != GDK_KEY_Down) return false;
            gtk_widget_grab_focus(grid->w); gtk_widget_queue_draw(grid->w);
            return true;
        });
        cats = gtk_list_box_new();
        on(cats, "row-selected", [this](GtkListBox *, GtkListBoxRow *row) {
            if (!row) return;
            cat = (const char *)g_object_get_data(G_OBJECT(row), "cat");
            if (!entry_text(search).empty()) set_entry(search, "");
            fill();
        });
        grid = std::make_unique<Grid>([this] { chosen(); }, [this] { insert(); }, "Sans 19");
        GtkWidget *side = scrolled(cats, { .h = GTK_POLICY_NEVER });
        gtk_widget_set_size_request(side, 160, -1);
        GtkWidget *right = scrolled(grid->w, { .h = GTK_POLICY_NEVER });
        GtkWidget *middle = hbox({ side, gtk_separator_new(GTK_ORIENTATION_VERTICAL), X(right) }, { .spacing = 0 });

        big = gtk_label_new(nullptr); gtk_widget_set_size_request(big, 72, 64);
        PangoAttrList *attrs = pango_attr_list_new();
        PangoFontDescription *f = pango_font_description_from_string("Sans 36");
        pango_attr_list_insert(attrs, pango_attr_font_desc_new(f)); pango_font_description_free(f);
        gtk_label_set_attributes(GTK_LABEL(big), attrs); pango_attr_list_unref(attrs);
        name_ = label("", "aqua-strong"); code = label("", "aqua-small", { .select = true }); status = label("", "aqua-small dim-label");
        for (GtkWidget *l : { name_, code, status }) gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        gtk_widget_set_can_focus(code, false);
        copy_button = button("Copy", [this] { copy(); }, false, 72);
        insert_button = button("Insert", [this] { insert(); }, true, 72);
        for (GtkWidget *b : { copy_button, insert_button }) gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
        GtkWidget *texts = vbox({ name_, code, status }, { .spacing = 1 }); gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
        GtkWidget *bottom = hbox({ big, X(texts), copy_button, insert_button });
        margins(bottom, 10, 18, 6, 10);
        GtkWidget *top = vbox({ search }, { .margin = 8 });
        pack(box, top); pack(box, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL)); pack(box, middle, true); pack(box, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL)); pack(box, bottom);

        Strs names = lib.categories();
        names.insert(names.begin(), RECENT);
        for (auto &n : names) {
            GtkWidget *row = gtk_list_box_row_new();
            g_object_set_data_full(G_OBJECT(row), "cat", g_strdup(n.c_str()), g_free);
            GtkWidget *l = label(swap_all(n, "Emoji Symbols", "Symbol Emoji"));
            g_object_set(l, "xpad", 8, "ypad", 3, nullptr);
            gtk_container_add(GTK_CONTAINER(row), l);
            gtk_container_add(GTK_CONTAINER(cats), row);
        }
        on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) {
            if (e->keyval != GDK_KEY_Escape) return false;
            gtk_widget_destroy(widget());
            return true;
        });
        watch();
        show_all();
        bool recent = !glyphs::recent_list(conf.text("characters", "recent")).empty() || names.size() < 2;
        gtk_list_box_select_row(GTK_LIST_BOX(cats), gtk_list_box_get_row_at_index(GTK_LIST_BOX(cats), recent ? 0 : 1));
        gtk_widget_grab_focus(search);
    }
    void destroyed() override;

    /* ---- the window that was in front, which Insert types into ---- */
    void watch()
    {
        screen = wnck_screen_get_default();
        if (!screen) return;
        wnck_screen_force_update(screen);
        WnckWindow *a = wnck_screen_get_active_window(screen);
        note(a ? a : wnck_screen_get_previously_active_window(screen));
        if (!target) for (GList *l = g_list_last(wnck_screen_get_windows_stacked(screen)); l; l = l->prev) if (note((WnckWindow *)l->data)) break;
        changed = on(screen, "active-window-changed", [this](WnckScreen *s, WnckWindow *old) { if (!note(wnck_screen_get_active_window(s))) note(old); });
        closed = on(screen, "window-closed", [this](WnckScreen *, WnckWindow *x) { if (x == target) target = nullptr; });
    }
    bool note(WnckWindow *x)
    {
        if (!x || wnck_window_get_pid(x) == getpid()) return false;
        WnckWindowType t = wnck_window_get_window_type(x);
        if (t != WNCK_WINDOW_NORMAL && t != WNCK_WINDOW_DIALOG && t != WNCK_WINDOW_UTILITY) return false;
        target = x;
        return true;
    }

    /* ---- what is shown ---- */
    bool drawable(const Str &t)                              // whether some installed font has it
    {
        auto i = known.find(t);
        if (i != known.end()) return i->second;
        pango_layout_set_text(probe, t.c_str(), -1);
        return known[t] = pango_layout_get_unknown_glyphs_count(probe) == 0;
    }
    void fill()
    {
        Str q = strip(entry_text(search)), empty;
        Vec<glyphs::ItemP> items;
        if (!q.empty()) { items = lib.search(q); empty = "Nothing is called that."; }
        else if (cat == RECENT) {
            for (auto &t : glyphs::recent_list(conf.text("characters", "recent"))) {                // in the tone it was used in
                auto i = lib.find(t);
                auto x = std::make_shared<glyphs::Item>(*i);
                x->codes.clear();
                for (const char *p = t.c_str(), *end = p + t.size(); p < end; p = g_utf8_next_char(p)) x->codes += (char32_t)g_utf8_get_char(p);
                items.push_back(x);
            }
            empty = "What you copy or insert appears here.";
        } else { items = lib.items(cat); empty = "No installed font can draw these."; }
        int tone = tone_now();
        std::erase_if(items, [&](const glyphs::ItemP &i) { return !drawable(i->text(tone)); });
        grid->show_items(std::move(items), tone, empty);
        gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(grid->w, GTK_TYPE_SCROLLED_WINDOW))), 0);
    }
    Str glyph() const { return grid->sel < (int)grid->texts.size() ? grid->texts[grid->sel] : Str(); }
    void chosen()
    {
        Str t = glyph();
        set_label(big, t);
        Str n = t.empty() ? Str() : lower(grid->items[grid->sel]->name);
        if (!n.empty()) { const char *second = g_utf8_next_char(n.c_str()); n = upper(n.substr(0, second - n.c_str())) + n.substr(second - n.c_str()); }
        set_label(name_, n);
        set_label(code, glyphs::codepoints(t));
        set_label(status, "");
        gtk_widget_set_sensitive(copy_button, !t.empty()); gtk_widget_set_sensitive(insert_button, !t.empty());
    }
    void used(const Str &t) { conf.set("characters", "recent", glyphs::recent_add(conf.text("characters", "recent"), t)); }
    void put(const Str &t)
    {
        if (later) stop(later);
        gtk_clipboard_set_text(board, t.data(), (int)t.size());
    }
    void copy()
    {
        Str t = glyph();
        if (t.empty()) return;
        put(t); used(t);
        set_label(status, "Copied to the Clipboard.");
    }
    void by_hand() { set_label(status, "Copied. Press Ctrl+V where you want it."); }
    void insert()
    {
        Str t = glyph();
        if (t.empty()) return;
        if (!conf.flag("characters", "paste") || !target) { copy(); by_hand(); return; }
        used(t);
        set_label(status, "");
        struct Asked { Keep<Picker> me; Str t; };
        gtk_clipboard_request_text(board, [](GtkClipboard *, const char *old, gpointer p) {
            std::unique_ptr<Asked> a((Asked *)p);
            if (!a->me->gone) a->me->have_old(a->t, old ? old : "");
        }, new Asked{ Keep<Picker>(this), t });
    }
    void have_old(const Str &t, const Str &old)
    {
        WnckWindow *x = target;
        if (!x) { put(t); by_hand(); return; }
        put(t);
        unsigned long xid = wnck_window_get_xid(x);
        guint32 now = gtk_get_current_event_time();
        if (!now && gtk_widget_get_window(widget())) now = gdk_x11_get_server_time(gtk_widget_get_window(widget()));
        wnck_window_activate(x, now);
        const char *group = wnck_window_get_class_group_name(x);
        Str n = lower(group ? group : "");
        bool term = std::any_of(std::begin(TERMINALS), std::end(TERMINALS), [&](const char *k) { return has(n, k); });
        Strs keys = term ? Strs{ "Control_L", "Shift_L", "v" } : Strs{ "Control_L", "v" };
        auto tries = std::make_shared<int>(0);
        after(40, [me = Keep<Picker>(this), xid, keys, old, tries] {
            if (me->gone) return false;
            ++*tries;
            auto active = x11::longs(x11::root(), "_NET_ACTIVE_WINDOW");
            if (active && !active->empty() && (*active)[0] == xid) {
                after(80, [me, keys, old] {
                    if (me->gone) return false;
                    if (!x11::press(keys)) me->by_hand();
                    else if (!old.empty()) me->later = after(700, [me, old] {
                        if (!me->gone) { me->later = 0; gtk_clipboard_set_text(me->board, old.data(), (int)old.size()); }
                        return false;
                    });
                    return false;
                });
                return false;
            }
            if (*tries < 25) return true;
            me->by_hand();
            return false;
        });
    }

    /* ---- keys and menus ---- */
    void act_copy() override
    {
        GtkWidget *f = gtk_window_get_focus(w);
        if (f && GTK_IS_EDITABLE(f) && gtk_editable_get_selection_bounds(GTK_EDITABLE(f), nullptr, nullptr)) gtk_editable_copy_clipboard(GTK_EDITABLE(f));
        else copy();
    }
    void act_tone(const Str &v)
    {
        conf.set("characters", "tone", (int)to_int(v).value_or(0));
        int at = grid->sel;
        fill();
        grid->select(at);
    }
};

struct Characters : App {
    Picker *window = nullptr;
    Characters()
    {
        ident = "org.cheetah.Characters"; name = "Characters"; icon = "cheetah-characters"; blurb = "Characters and emoji, ready to type.";
        help_topic = "apps";
        create();
    }
    Items menus() override
    {
        Items tones;
        for (size_t i = 0; i < glyphs::TONES.size(); i++) tones.push_back({ glyphs::TONES[i], "win.tone::" + std::to_string(i) });
        return { { "File", Items{ { "Insert", "win.insert", "<Primary>Return" }, nullptr, { "Close", "win.close", "<Primary>w" } } },
                 { "Edit", Items{ { "Cut", "win.cut", "<Primary>x" }, { "Copy", "win.copy", "<Primary>c" }, { "Paste", "win.paste", "<Primary>v" }, { "Select All", "win.select-all", "<Primary>a" },
                                  nullptr, { "Find", "win.find", "<Primary>f" }, nullptr, { "Clear Recently Used", "win.clear-recent" } } },
                 { "View", Items{ { "Skin Tone", tones } } }, WINDOW, HELP };
    }
    void activate() override
    {
        if (!window) window = new Picker(this);
        window->present();
    }
};

void Picker::destroyed()
{
    if (screen) { if (changed) g_signal_handler_disconnect(screen, changed); if (closed) g_signal_handler_disconnect(screen, closed); }
    if (later) stop(later);
    static_cast<Characters *>(app)->window = nullptr;
}

PROGRAM(Characters)
