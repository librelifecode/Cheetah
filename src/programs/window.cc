/* A Finder window: toolbar, status line and one of the three views.  As cheetah/finder/window.py. */
#include "finder.h"

#include <cmath>

namespace finder {
using model::scheme;
static const char *const VIEWS[] = { "icon", "list", "column" };
static bool known_view(const Str &s) { return s == "icon" || s == "list" || s == "column"; }

/* The three-part View control. */
static GtkWidget *view_button(FinderWindow *win)
{
    GtkWidget *a = mk(GTK_TYPE_DRAWING_AREA, { { "valign", GTK_ALIGN_CENTER } });
    auto down = std::make_shared<int>(-1);
    gtk_widget_set_size_request(a, 78, 24);
    gtk_widget_add_events(a, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);
    on(a, "button-press-event", [a, down](GtkWidget *, GdkEventButton *e) { *down = std::min(2, std::max(0, (int)std::floor(e->x / 26))); gtk_widget_queue_draw(a); });
    on(a, "button-release-event", [a, down, win](GtkWidget *, GdkEventButton *e) {
        int k = std::exchange(*down, -1);
        gtk_widget_queue_draw(a);
        if (k >= 0 && k == (int)std::floor(e->x / 26)) win->set_view(VIEWS[k]);
        return true;
    });
    gtk_widget_set_tooltip_text(a, "Show as icons, a list or columns");
    on(a, "draw", [down, win](GtkWidget *, cairo_t *cr) {
        bool night = dark();
        rounded(cr, .5, .5, 77, 22, 4);
        cairo_path_t *path = cairo_copy_path(cr);
        cairo_save(cr); cairo_clip(cr);
        for (int k = 0; k < 3; k++) {
            bool on = win->kind == VIEWS[k];
            RGB c[3] = { { 1, 1, 1 }, { .90, .90, .91 }, { .98, .98, .98 } };
            if (on || *down == k) { c[0] = accent().light; c[1] = accent().deep; c[2] = accent().glow; }
            else if (night) { c[0] = { .44, .44, .46 }; c[1] = { .29, .29, .31 }; c[2] = { .38, .38, .40 }; }
            Gradient g(0, 0, 0, 23);
            g.stop(0, c[0]).stop(.5, c[1]).stop(1, c[2]);
            cairo_rectangle(cr, k * 26, 0, 26, 24); g.use(cr); cairo_fill(cr);
            rgb(cr, on ? RGB{ .05, .1, .25 } : night ? RGB{ .88, .88, .9 } : RGB{ .25, .25, .28 });
            double x = k * 26 + 7, y = 6;
            if (k == 0) { for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) cairo_rectangle(cr, x + i * 7, y + j * 6.5, 4.6, 4.6); cairo_fill(cr); }
            else if (k == 1) { for (int j = 0; j < 4; j++) cairo_rectangle(cr, x, y + j * 3.2, 12, 1.4); cairo_fill(cr); }
            else {
                cairo_set_line_width(cr, 1.2); cairo_rectangle(cr, x + .1, y - .1, 12, 11);
                for (int i : { 4, 8 }) { cairo_move_to(cr, x + i + .1, y); cairo_line_to(cr, x + i + .1, y + 11); }
                cairo_stroke(cr);
            }
        }
        cairo_restore(cr);
        cairo_set_line_width(cr, 1); cairo_set_source_rgba(cr, .35, .35, .4, .9);
        for (int k : { 1, 2 }) { cairo_move_to(cr, k * 26 + .5, 1); cairo_line_to(cr, k * 26 + .5, 23); cairo_stroke(cr); }
        cairo_append_path(cr, path); cairo_stroke(cr);
        cairo_path_destroy(path);
    });
    return a;
}

static int size_of(const Json *kept, size_t n)
{
    if (kept) { auto &l = (*kept)["size"].list; return n < l.size() ? (int)l[n].whole() : 0; }
    Strs p = split(conf.text("finder", "window_size", "640x400"), "x");
    return n < p.size() ? atoi(p[n].c_str()) : 0;
}
static Strs texts(const Json &j) { Strs v; for (auto &x : j.list) v.push_back(x.text()); return v; }
static Strs last_of(const Strs &v, size_t n) { return Strs(v.end() - (long)std::min(n, v.size()), v.end()); }

FinderWindow::FinderWindow(Finder *a, const Str &where, const Json *kept) : Finding(a, "", size_of(kept, 0), size_of(kept, 1)), uri(where)
{
    kind = kept ? (*kept)["view"].text() : "";
    if (!known_view(kind)) kind = conf.text("finder", "view");
    if (!known_view(kind)) kind = "icon";
    by = conf.text("finder", "sort"); rev = conf.flag("finder", "sort_reversed");
    if (kept) { by = (*kept)["sort"].text(); rev = (*kept)["reversed"].truth(); back = texts((*kept)["back"]); forward = texts((*kept)["forward"]); }
    size = conf.whole("finder", "icon_size");
    act_text("view", kind, [this](Str k) { set_view(k); });
    act_text("sort", by, [this](Str k) { sort_by(k, false); });
    act_flag("hidden", conf.flag("finder", "show_hidden"), [](bool on) { conf.set("finder", "show_hidden", on); });
    act("back", [this] { navigate(true); }); act("forward", [this] { navigate(false); }); act("up", [this] { up(); });
    act("view-options", [this] { view_options(this); }); act("reload", [this] { if (kind == "column") show_place(); else if (folder) folder->reload(); }); act("clean-up", [this] { sort_by("name", false); });
    act("connect", [this] { connect_dialog(this); }); act("go-to", [this] { go_to_folder(this); });
    act("close-all", [this] { Vec<Keep<FinderWindow>> all; for (auto *x : finder->browsers()) all.push_back(x); for (auto &x : all) x->destroy(); });

    Toolbar *t = add_toolbar(conf.flag("finder", "toolbar"));
    back_btn = t->tool("go-previous", "Back", [this] { navigate(true); });
    vb = view_button(this);
    t->add(vb, "View");
    t->space(false, true);
    struct Go { const char *icon, *text; Str where; };
    for (auto &[icon, text, to] : Vec<Go>{ { "computer", "Computer", "computer:///" }, { "user-home", "Home", uri_of(home()) }, { "folder-favorites", "Favorites", "favorites:///" }, { "folder-applications", "Applications", "applications:///" } })
        takes(t->tool(icon, text, [this, to = to] { go_to(to); }), to);
    status = label("", "aqua-small", { .x = .5, .ellipsize = PANGO_ELLIPSIZE_END });
    bar = hbox({ X(status) }, { .spacing = 6 }); style(bar, "finder-status");
    empty_btn = button("Empty", [this] { finder->empty_trash(this); }); gtk_widget_set_no_show_all(empty_btn, true); style(empty_btn, "small");
    pack_end(bar, empty_btn);
    pack(box, bar);
    holder = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0); style(holder, "finder-view");
    pack(box, holder, true);
    on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return keys(e); });
    on(w, "configure-event", [this] {
        if (gtk_window_is_maximized(w) || !gtk_widget_get_realized(widget())) return;
        int x, y;
        gtk_window_get_size(w, &x, &y);
        last_size = fmt("%dx%d", x, y);
    });
    on(w, "notify::is-active", [this] { if (gtk_window_is_active(w) && !gone) update_actions(); });
    on(w, "realize", [this] { path_hint(); });
    watch = conf.watch([this] { conf_changed(); });
    make_view();
    go_to(uri, false, false);
    if (kept) put_back(*kept);
    show_all();
    view->focus_view();
}

/* --- over a reload of the desktop */
Json FinderWindow::keep()
{
    auto x = xid();
    auto first = [](std::optional<Vec<unsigned long>> v) -> std::optional<unsigned long> { if (v && !v->empty()) return (*v)[0]; return {}; };
    auto state = x11::longs(x, "_NET_WM_STATE");
    int a, b, px, py;
    gtk_window_get_size(w, &a, &b); gtk_window_get_position(w, &px, &py);
    if (!last_size.empty()) sscanf(last_size.c_str(), "%dx%d", &a, &b);
    Strs sel = uris();
    if (sel.size() > 200) sel.resize(200);
    auto desk = first(x11::longs(x, "_NET_WM_DESKTOP"));
    return Json::object({ { "place", here() }, { "view", kind }, { "sort", by }, { "reversed", rev }, { "back", last_of(back, 20) }, { "forward", last_of(forward, 20) }, { "selected", sel }, { "size", Json::array({ a, b }) }, { "at", Json::array({ px, py }) },
                          { "maximized", (bool)gtk_window_is_maximized(w) }, { "minimized", state && std::find(state->begin(), state->end(), x11::atom("_NET_WM_STATE_HIDDEN")) != state->end() }, { "desktop", desk ? Json((int64_t)*desk) : Json() },
                          { "front", first(x11::longs(x11::root(), "_NET_ACTIVE_WINDOW")) == x } });
}

void FinderWindow::put_back(const Json &d)                  // Before it is shown: where it was, and without coming to the front unless it was there.
{
    gtk_window_set_focus_on_map(w, d["front"].truth());
    if (auto &at = d["at"].list; at.size() == 2) gtk_window_move(w, (int)at[0].whole(), (int)at[1].whole());
    if (d["maximized"].truth()) gtk_window_maximize(w);
    if (d["minimized"].truth()) gtk_window_iconify(w);
    gtk_widget_realize(widget());
    if (d["desktop"].number()) x11::set_longs(xid(), "_NET_WM_DESKTOP", { (unsigned long)d["desktop"].whole() });
    select_later(texts(d["selected"]));
}

/* --- place */
void FinderWindow::go_to(const Str &to, bool other_window, bool remember)
{
    if (to.starts_with("volume:")) return;
    if (other_window) { finder->open_folder(to); return; }
    if (remember && to != here()) { back.push_back(here()); forward.clear(); }
    uri = to;
    show_place();
}

void FinderWindow::show_place()
{
    if (folder) { folder->close(); folder = {}; }
    if (kind == "column") ((ColumnView *)view.p)->show_place(uri);
    else {
        view->set_items({});
        folder = new model::Folder(uri, [me = Keep<FinderWindow>(this)](model::Folder *f) { if (!me->gone) me->folder_changed(f); }, [me = Keep<FinderWindow>(this)](model::Folder *f, const Trouble &e) { if (!me->gone) me->folder_failed(f, e); });
    }
    place_changed();
}

void FinderWindow::place_changed()
{
    Str u = here();
    title(model::title_of(u));
    gtk_window_set_icon(w, nullptr); gtk_window_set_icon_name(w, "cheetah-finder");
    gtk_widget_set_sensitive(back_btn, !back.empty());
    enable("back", !back.empty()); enable("forward", !forward.empty()); enable("up", !model::parent_of(u).empty());
    show(empty_btn, u == "trash:///");
    if (gtk_widget_get_realized(widget()) && scheme(u) == "file") path_hint();
    finder->remember_place(u);
    update_status(); update_actions();
}

void FinderWindow::path_hint() { if (!take(g_file_get_path(model::file_for(here()))).empty() && xid()) x11::set_longs(xid(), "_CHEETAH_FOLDER", { 1 }); }

void FinderWindow::navigate(bool backwards)
{
    Strs &src = backwards ? back : forward, &dst = backwards ? forward : back;
    if (src.empty()) return;
    Str was = here();
    dst.push_back(was);
    uri = src.back(); src.pop_back();
    show_place();
    later = { was };                                        // come back to where we were
}

void FinderWindow::folder_changed(model::Folder *f)
{
    if (folder && f == folder.p && view) view->set_items(model::ordered(f->shown(), by, rev));
    choose_later();
    update_status(); update_actions();
}

void FinderWindow::folder_failed(model::Folder *f, const Trouble &e)
{
    if ((!folder || f != folder.p) && kind != "column") return;
    if (ops::is_err(e, { G_IO_ERROR_NOT_MOUNTED })) { mount_enclosing(f); return; }
    if (ops::is_err(e, { G_IO_ERROR_NOT_FOUND })) {         // the folder went away: move up to one that exists
        File x = f->file;
        while (x && !ops::exists(x)) x = own(g_file_get_parent(x));
        idle([me = Keep<FinderWindow>(this), to = x ? take(g_file_get_uri(x)) : uri_of(home())] { if (me->view) me->go_to(to, false, false); });
        return;
    }
    alert(this, fmt("“%s” could not be opened.", model::title_of(f->uri)), ops::explain(e));
}

void FinderWindow::mount_enclosing(model::Folder *f)
{
    auto op = own(gtk_mount_operation_new(w));
    g_file_mount_enclosing_volume(f->file, G_MOUNT_MOUNT_NONE, op, nullptr, [](GObject *o, GAsyncResult *r, gpointer p) {
        Keep<FinderWindow> me(*std::unique_ptr<Keep<FinderWindow>>((Keep<FinderWindow> *)p));
        Err e;
        if (!g_file_mount_enclosing_volume_finish(G_FILE(o), r, &e)) {
            if (!e.is(G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED) && !e.is(G_IO_ERROR, G_IO_ERROR_CANCELLED) && !e.is(G_IO_ERROR, G_IO_ERROR_ALREADY_MOUNTED)) alert(me->gone ? Parent(nullptr) : Parent(me.p), "The server could not be reached.", e.text());
            return;
        }
        if (me->view) me->show_place();
    }, new Keep<FinderWindow>(this));
}

void FinderWindow::select_later(const Strs &u, bool edit) { later = u; edit_later = edit; choose_later(); }

void FinderWindow::choose_later()
{
    if (later.empty() || !view) return;
    Strs hit;
    for (auto &u : later) if (view->has(u)) hit.push_back(u);
    if (hit.empty()) return;
    later.clear();
    view->select(hit);
    if (!std::exchange(edit_later, false)) return;
    for (auto &i : view->selected()) if (i->uri == hit[0]) { idle([v = view, i] { if (!v->gone) v->start_edit(i); }); return; }
}

/* --- views */
void FinderWindow::make_view()
{
    if (view) { view->close(); gtk_widget_destroy(view->w); idle([old = view] {}); }
    if (kind == "icon") view = new IconView(this); else if (kind == "list") view = new ListView(this); else view = new ColumnView(this);
    pack(holder, view->w, true);
    gtk_widget_show_all(view->w);
}

void FinderWindow::set_view(const Str &k)
{
    if (k == kind || !known_view(k)) return;
    Strs sel = uris();
    Str where = here(), to = k;
    kind = to; uri = where;
    make_view();
    show_place();
    later = sel;
    set_state("view", to);
    gtk_widget_queue_draw(vb);
    conf.set("finder", "view", to);
    view->focus_view();
}

void FinderWindow::sort_by(const Str &k, bool flip)
{
    Str to = k;
    rev = flip && to == by ? !rev : false;
    by = to;
    set_state("sort", to);
    conf.set("finder", "sort", to); conf.set("finder", "sort_reversed", rev);
    refresh();
}

void FinderWindow::refresh() { if (kind == "column") view->set_items({}); else if (folder) folder_changed(folder); }

void FinderWindow::conf_changed()
{
    if (gone) return;
    set_state("hidden", conf.flag("finder", "show_hidden"));
    size = conf.whole("finder", "icon_size");
    gtk_widget_queue_draw(vb);                              // its colours are not the theme's
    refresh();
}

/* --- status line */
void FinderWindow::selection_changed()
{
    if (!busy) busy = idle([this] { busy = 0; if (view) { update_status(); update_actions(); finder->selection_changed(this); } });
}

void FinderWindow::update_status()
{
    auto *c = kind == "column" && view ? (ColumnView *)view.p : nullptr;
    Keep<model::Folder> f = kind != "column" ? folder : c && !c->columns.empty() ? c->columns.back()->folder : Keep<model::Folder>();
    if (!f) return;
    if (f->loading && f->items.empty()) { set_label(status, "Loading…"); return; }
    List sel = c ? c->columns.back()->chosen() : view->selected();
    size_t n = f->shown().size();
    Str t = !sel.empty() ? fmt("%d of %d selected", sel.size(), std::max(n, sel.size())) : n ? ops::plural((int64_t)n, "item") : "No items";
    int64_t total = 0;
    for (auto &i : sel) if (i->size > 0) total += i->size;
    if (total) t += fmt(" (%s)", human_size((double)total));
    if (f->free) t += fmt(", %s available", human_size((double)*f->free));
    set_label(status, t);
    gtk_widget_set_sensitive(empty_btn, n > 0);
}

/* --- actions */
void FinderWindow::up()
{
    Str was = here(), p = model::parent_of(was);
    if (!p.empty()) { go_to(p); later = { was }; }
}

void FinderWindow::act_select_all()
{
    GtkWidget *f = gtk_window_get_focus(w);
    if (f && GTK_IS_ENTRY(f)) gtk_editable_select_region(GTK_EDITABLE(f), 0, -1);
    else view->select_all();
}

void FinderWindow::toggle_toolbar() { Window::toggle_toolbar(); conf.set("finder", "toolbar", (bool)gtk_widget_get_visible(toolbar->w)); }

Items FinderWindow::view_entries()
{
    return { { "Arrange", Items{ { "by Name", "win.sort::name" }, { "by Date Modified", "win.sort::date" }, { "by Size", "win.sort::size" }, { "by Kind", "win.sort::kind" } } }, { "Show Hidden Items", "win.hidden" }, { "Show View Options", "win.view-options" } };
}

bool FinderWindow::keys(GdkEventKey *e)
{
    GtkWidget *f = gtk_window_get_focus(w);
    if (f && GTK_IS_ENTRY(f)) return false;
    if (quick_key(e)) return true;
    guint mod = e->state & gtk_accelerator_get_default_mod_mask();
    switch (e->keyval) {
    case GDK_KEY_BackSpace: if (!mod) { navigate(true); return true; } break;
    case GDK_KEY_Delete: if (mod == GDK_SHIFT_MASK) act_delete(); else if (!mod) act_trash(); return !mod || mod == GDK_SHIFT_MASK;
    case GDK_KEY_Escape: if (!cut_uris().empty()) { cut_uris().clear(); finder->redraw(); } break;
    case GDK_KEY_slash: case GDK_KEY_asciitilde: if (!(mod & ~(guint)GDK_SHIFT_MASK)) { go_to_folder(this); return true; } break;
    }
    return false;
}

void FinderWindow::takes(GtkWidget *b, const Str &where)
{
    gtk_drag_dest_set(b, GTK_DEST_DEFAULT_HIGHLIGHT, TARGETS, 1, ACTIONS);
    on(b, "drag-motion", [where](GtkWidget *, GdkDragContext *c, int, int, guint t) {
        Str s = scheme(where);
        guint a = 0;
        if (s == "favorites" && gdk_drag_context_get_actions(c) & GDK_ACTION_LINK) a = GDK_ACTION_LINK; else if (s == "file" || s == "favorites") a = drop_action(c, "");
        gdk_drag_status(c, (GdkDragAction)a, t);
        return true;
    });
    on(b, "drag-drop", [](GtkWidget *x, GdkDragContext *c, int, int, guint t) { take_drop(x, c, t); return true; });
    on(b, "drag-data-received", [this, where](GtkWidget *, GdkDragContext *c, int, int, GtkSelectionData *d, guint, guint t) {
        Strs u = dropped_uris(d);
        GdkDragAction a = gdk_drag_context_get_selected_action(c);
        gtk_drag_finish(c, !u.empty(), false, t);
        if (!u.empty()) land(u, nullptr, a, nullptr, where);
    });
}

void FinderWindow::destroyed()
{
    conf.unwatch(watch);
    stop(busy);
    if (!last_size.empty() && last_size != conf.text("finder", "window_size", "")) conf.set("finder", "window_size", last_size);
    if (folder) { folder->close(); folder = {}; }
    if (view) { view->close(); idle([old = view] {}); view = {}; }
    finder->window_gone(this);
}
}
