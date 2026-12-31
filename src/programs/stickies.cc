/* Stickies: notes that stay on the desktop.  They are saved as you type. */
#include "spelling.h"

#include <cerrno>
#include <unistd.h>

struct Paper { const char *name, *paper, *bar; };
static const Paper COLORS[] = { { "Yellow", "#fef49c", "#fdea3d" }, { "Blue", "#adf4ff", "#7ee3f6" }, { "Green", "#b2ff9b", "#8af06c" }, { "Pink", "#ffc7e9", "#ff9fd9" }, { "Purple", "#d6c9ff", "#b9a6fb" }, { "Gray", "#eeeeee", "#d2d2d2" } };
static const char *WELCOME = "Stickies\n\nWrite something here. Notes are saved while you type.\n\n• Drag the bar at the top to move a note.\n• Double-click it to roll the note up.\n• The Color menu changes the paper.";
static Str saved() { return path_join(user_data(), "cheetah", "stickies.json"); }
static Str at_login() { return path_join(user_config(), "autostart", "org.cheetah.Stickies.desktop"); }
static const Paper &paper(const Str &name) { for (auto &p : COLORS) if (name == p.name) return p; return COLORS[0]; }

struct Stickies;

struct Note : Win {
    Stickies *app;
    Json d;
    GtkTextBuffer *buf;
    GtkWidget *view, *bar, *sw, *grip;
    Ref<GtkCssProvider> provider;

    Note(Stickies *app, const Json &d);
    bool rolled() const { return d["rolled"].truth(); }
    void dress();
    void draw_bar(cairo_t *cr);
    bool press(GdkEventButton *e);
    void roll();
    void size(int by);
    Str text();
    Str heading() { return cut(split(strip(text()), "\n")[0], 0, 40); }
    void export_();
    void shut();
    const Json &data();
};

struct Stickies : App {
    Vec<Keep<Note>> notes;
    guint timer = 0;
    std::optional<Str> kept;

    Stickies() { ident = "org.cheetah.Stickies"; name = "Stickies"; icon = "cheetah-stickies"; blurb = "Little notes on your desktop."; help_topic = "apps"; create(); }

    Items menus() override
    {
        Items colors;
        for (auto &c : COLORS) colors.push_back({ c.name, Str("win.color::") + c.name });
        return { { "File", Items{ { "New Note", "app.new", "<Primary>n" }, { "Import Text…", "app.import" }, { "Export Text…", "win.export" }, nullptr, { "Delete Note…", "win.close", "<Primary>w" }, nullptr, { "Open at Login", "app.at-login" } } },
                 { EDIT_PLAIN.label, EDIT_PLAIN.sub + Items{ nullptr, spelling::menu(), { "Special Characters…", "app.characters" } } },
                 { "Note", Items{ { "Bigger Text", "win.bigger", "<Primary>plus" }, { "Smaller Text", "win.smaller", "<Primary>minus" }, nullptr, { "Keep in Front", "win.front" }, { "Roll Up", "win.roll", "<Primary>r" } } }, { "Color", colors }, HELP };
    }

    void actions() override
    {
        act("new", [this] { fresh(); });
        act("import", [this] { import(); });
        act("characters", [] { spawn({ "cheetah-characters" }); });
        act_flag("at-login", exists(at_login()), [](bool on) {
            if (on) { make_dirs(dir_name(at_login())); write_file(at_login(), "[Desktop Entry]\nType=Application\nName=Stickies\nExec=cheetah-stickies\nIcon=cheetah-stickies\n"); }
            else if (exists(at_login())) unlink(at_login().c_str());
        });
    }

    void activate() override
    {
        if (!notes.empty()) { for (auto &n : notes) gtk_window_present(n->w); return; }
        Json all;
        try { all = Json::parse(read_file(saved())); }
        catch (const Trouble &e) {
            Json d = Json::object();
            if (e.domain == G_FILE_ERROR && e.code == ENOENT) { d.set("text", WELCOME); d.set("w", 260); d.set("h", 230); }
            else {                                                      // never overwrite notes that could not be read
                Str why = e.domain == G_FILE_ERROR ? fmt("[Errno %d] %s: '%s'", e.code, e.what(), saved()) : e.what();
                if (exists(saved())) rename(saved().c_str(), (saved() + ".damaged").c_str());
                d.set("text", fmt("The saved notes could not be read (%s). The old file was kept as %s.damaged", why, saved()));
            }
            all = Json::array({ d });
        }
        if (all.list.empty()) all = Json::array({ Json::object() });
        for (auto &d : all.list) notes.emplace_back(new Note(this, d));
    }

    void fresh()
    {
        auto *last = dynamic_cast<Note *>(Win::of(active()));
        Json d = Json::object();
        if (last) d.set("color", last->d["color"].text("Yellow"));
        auto *n = new Note(this, d);
        notes.emplace_back(n); gtk_window_present(n->w);
    }

    void import()
    {
        file_dialog(active(), {}, [this](Str p) {
            Str t;
            try { t = cut(swap_all(swap_all(valid(read_file(p)), "\r\n", "\n"), "\r", "\n"), 0, 200000); }
            catch (const Trouble &e) { alert(nullptr, "The file could not be read.", e.what()); return; }
            Json d = Json::object();
            d.set("text", t); notes.emplace_back(new Note(this, d)); save_soon();
        });
    }

    void save_soon() { if (!timer) timer = after(700, [this] { timer = 0; save(); }); }

    void save()
    {
        stop(timer);
        Json all = Json::array();
        for (auto &n : notes) all.list.push_back(n->data());
        Str now = all.dump(1);
        if (now == kept) return;                                        // a window event, but nothing to write
        make_dirs(dir_name(saved()));
        replace_file(saved(), now); kept = now;
    }

    void act_quit() override
    {
        save();
        for (auto &n : Vec<Keep<Note>>(notes)) gtk_widget_destroy(n->widget());
        g_application_quit(G_APPLICATION(App::app));
    }
    void shutdown() override { if (timer) save(); }
};

Note::Note(Stickies *a, const Json &data) : app(a), d(data)
{
    adopt(GTK_WINDOW(mk(GTK_TYPE_APPLICATION_WINDOW, { { "application", a->App::app }, { "title", "Note" }, { "decorated", false } })));
    int W = (int)d["w"].whole(240), H = (int)d["h"].whole(200);
    gtk_window_set_default_size(w, W, H);
    if (d.has("x")) {
        gtk_window_move(w, (int)d["x"].whole(), (int)d["y"].whole());
        gtk_widget_realize(widget());
        gdk_display_sync(gdk_display_get_default());
        x11::set_longs(xid(), "_CHEETAH_KEEP_PLACE", { 1 });      // a note stays on the screen it was left on
    }
    buf = gtk_text_buffer_new(nullptr);
    gtk_text_buffer_set_text(buf, d["text"].text().c_str(), -1);
    view = mk(GTK_TYPE_TEXT_VIEW, { { "buffer", buf }, { "wrap-mode", GTK_WRAP_WORD_CHAR }, { "left-margin", 6 }, { "right-margin", 6 }, { "top-margin", 4 }, { "bottom-margin", 6 } });
    g_object_unref(buf);
    bar = gtk_drawing_area_new(); gtk_widget_set_size_request(bar, -1, 13);
    gtk_widget_add_events(bar, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);
    on(bar, "draw", [this](GtkWidget *, cairo_t *cr) { draw_bar(cr); }); on(bar, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return press(e); });
    sw = mk(GTK_TYPE_SCROLLED_WINDOW, { { "hscrollbar-policy", GTK_POLICY_NEVER } }); gtk_container_add(GTK_CONTAINER(sw), view);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_EXTERNAL);
    grip = mk(GTK_TYPE_EVENT_BOX, { { "halign", GTK_ALIGN_END }, { "valign", GTK_ALIGN_END } });
    gtk_widget_set_size_request(grip, 12, 12); gtk_event_box_set_visible_window(GTK_EVENT_BOX(grip), false);
    gtk_widget_add_events(grip, GDK_BUTTON_PRESS_MASK);
    on(grip, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { gtk_window_begin_resize_drag(w, GDK_WINDOW_EDGE_SOUTH_EAST, 1, (int)e->x_root, (int)e->y_root, e->time); });
    on(grip, "draw", [](GtkWidget *, cairo_t *cr) {
        cairo_set_source_rgba(cr, 0, 0, 0, .25); cairo_set_line_width(cr, 1);
        for (int k : { 3, 6, 9 }) { cairo_move_to(cr, 11.5, k + .5); cairo_line_to(cr, k + .5, 11.5); cairo_stroke(cr); }
    }, true);
    GtkWidget *o = gtk_overlay_new(); gtk_container_add(GTK_CONTAINER(o), sw); gtk_overlay_add_overlay(GTK_OVERLAY(o), grip);
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0); pack(v, bar); pack(v, o, true);
    gtk_container_add(GTK_CONTAINER(w), v);
    provider = own(gtk_css_provider_new());
    for (auto *x : { widget(), view }) gtk_style_context_add_provider(gtk_widget_get_style_context(x), GTK_STYLE_PROVIDER(provider.p), GTK_STYLE_PROVIDER_PRIORITY_USER);
    act("close", [this] { shut(); });
    for (auto *n : { "cut", "copy", "paste" }) act(n, [this, s = Str(n) + "-clipboard"] { emit(view, s.c_str()); });
    act("select-all", [this] { g_signal_emit_by_name(view, "select-all", true); });
    act("bigger", [this] { size(1); }); act("smaller", [this] { size(-1); });
    act("roll", [this] { roll(); }); act("export", [this] { export_(); });
    act_text("color", d["color"].text("Yellow"), [this](Str v) { d.set("color", v); dress(); app->save_soon(); });
    act_flag("front", d["front"].truth(), [this](bool on) { d.set("front", on); gtk_window_set_keep_above(w, on); app->save_soon(); });
    spelling::install(this, view, "stickies");
    gtk_window_set_keep_above(w, d["front"].truth());
    dress();
    on(buf, "changed", [a] { a->save_soon(); }); on(w, "configure-event", [a] { a->save_soon(); }); on(w, "delete-event", [this] { shut(); return true; });
    on(w, "notify::is-active", [this] { gtk_widget_queue_draw(bar); });
    gtk_widget_show_all(widget());
    if (rolled()) { gtk_widget_hide(gtk_widget_get_parent(sw)); gtk_window_resize(w, W, 13); }
    gtk_widget_grab_focus(view);
}

void Note::dress()
{
    const char *p = paper(d["color"].text()).paper;
    gtk_css_provider_load_from_data(provider, fmt("window, textview, textview text { background: %s; background-color: %s; color: #1c1c14; } textview { font-size: %dpt; }", p, p, d["size"].whole(11)).c_str(), -1, nullptr);
    gtk_widget_queue_draw(bar);
}

void Note::draw_bar(cairo_t *cr)
{
    rgb(cr, hex(paper(d["color"].text()).bar)); cairo_paint(cr);
    if (gtk_window_is_active(w)) { cairo_set_source_rgba(cr, 0, 0, 0, .45); cairo_set_line_width(cr, 1); cairo_rectangle(cr, 3.5, 3.5, 6, 6); cairo_stroke(cr); }
    if (rolled()) { cairo_set_source_rgba(cr, 0, 0, 0, .75); cairo_set_font_size(cr, 9); cairo_move_to(cr, 16, 10); cairo_show_text(cr, heading().c_str()); }
    cairo_set_source_rgba(cr, 0, 0, 0, .18); cairo_rectangle(cr, 0, 12, gtk_widget_get_allocated_width(bar), 1); cairo_fill(cr);
}

bool Note::press(GdkEventButton *e)
{
    if (e->button == 3) {
        Items m;
        for (auto &c : COLORS) m.push_back({ c.name, Str("win.color::") + c.name });
        popup(widget(), m + Items{ nullptr, { "Keep in Front", "win.front" }, { "Roll Up", "win.roll" }, nullptr, { "New Note", "app.new" }, { "Delete Note…", "win.close" } }, e);
        return true;
    }
    if (e->button != 1) return false;
    if (e->type == GDK_2BUTTON_PRESS) roll();
    else if (e->x < 13 && gtk_window_is_active(w)) shut();
    else if (e->type == GDK_BUTTON_PRESS) gtk_window_begin_move_drag(w, 1, (int)e->x_root, (int)e->y_root, e->time);
    return true;
}

void Note::roll()
{
    GtkWidget *body = gtk_widget_get_parent(sw);
    if (!rolled()) {
        int W, H;
        gtk_window_get_size(w, &W, &H); d.set("w", W); d.set("h", H); d.set("rolled", true);
        gtk_widget_hide(body); gtk_window_resize(w, W, 13);
    } else { d.set("rolled", false); gtk_widget_show(body); gtk_window_resize(w, (int)d["w"].whole(240), (int)d["h"].whole(200)); }
    gtk_widget_queue_draw(bar); app->save_soon();
}

void Note::size(int by) { d.set("size", std::clamp<int64_t>(d["size"].whole(11) + by, 7, 40)); dress(); app->save_soon(); }
Str Note::text() { GtkTextIter a, b; gtk_text_buffer_get_bounds(buf, &a, &b); return take(gtk_text_buffer_get_text(buf, &a, &b, true)); }

void Note::export_()
{
    Str n = swap_all(heading(), "/", "-");
    file_dialog(this, { .save = true, .title = "Export Text", .name = (n.empty() ? "Note" : n) + ".txt" }, [me = Keep<Note>(this)](Str p) {
        try { write_file(split_ext(p).second.empty() ? p + ".txt" : p, me->text()); }
        catch (const Trouble &e) { alert(me.p, "The note could not be exported.", e.what()); }
    });
}

void Note::shut()
{
    auto gone = [me = Keep<Note>(this)](Str b) {
        if (b != "Delete") return;
        std::erase_if(me->app->notes, [&](auto &n) { return n.p == me.p; }); gtk_widget_destroy(me->widget()); me->app->save();
    };
    if (strip(text()).empty()) { gone("Delete"); return; }
    alert(this, "Do you want to delete this note?", "It cannot be brought back.", { .buttons = { "Cancel", "Delete" }, .def = "Cancel" }, gone);
}

const Json &Note::data()
{
    int x, y;
    d.set("text", text());
    gtk_window_get_position(w, &x, &y); d.set("x", x); d.set("y", y);
    if (!rolled()) { gtk_window_get_size(w, &x, &y); d.set("w", x); d.set("h", y); }
    return d;
}

PROGRAM(Stickies)
