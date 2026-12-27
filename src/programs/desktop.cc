/* The desktop: the picture, the disks, and whatever is in ~/Desktop.  As cheetah/finder/desktop.py. */
#include "finder.h"
#include "wallpaper.h"
#include <gio/gdesktopappinfo.h>

namespace finder {
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
Str desktop_dir()
{
    const char *x = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP);
    Str d = x ? x : "";
    if (d.empty() || real_path(d) == real_path(home())) d = path_join(home(), "Desktop");
    make_dirs(d);
    return d;
}

Desktop::Desktop(Finder *a) : Finding(a, "Desktop", 0, 0, false)
{
    act_flag("grid", conf.flag("desktop", "grid"), [](bool on) { conf.set("desktop", "grid", on); });
    act("clean-up", [this] { icons()->fixed.clear(); icons()->relayout(); adopt_positions(); });
    act("view-options", [this] { view_options(this); }); act("connect", [this] { connect_dialog(this); }); act("go-to", [this] { go_to_folder(this); });
    act("change-picture", [] { spawn({ "cheetah-preferences", "desktop" }); });
    act("minimize", [] {});
    gtk_window_set_type_hint(w, GDK_WINDOW_TYPE_HINT_DESKTOP);
    gtk_window_set_decorated(w, false); gtk_window_set_skip_taskbar_hint(w, true); gtk_window_set_skip_pager_hint(w, true); gtk_window_set_accept_focus(w, true);
    style(widget(), "desktop");
    dir = desktop_dir();
    view = new IconView(this, true);
    pack(box, view->w, true);
    load_positions(); icons()->grid = conf.flag("desktop", "grid");
    screen = gtk_window_get_screen(w);
    for (auto *s : { "size-changed", "monitors-changed" }) on(screen, s, [this] { settle(); });
    static auto volumes = own(g_volume_monitor_get());
    for (auto *s : { "mount-added", "mount-removed", "volume-added", "volume-removed", "volume-changed" }) on(volumes.p, s, [this] { after(250, [this] { refresh(); }); });
    conf.watch([this] { conf_changed(); });
    changed_at = g_get_monotonic_time();
    after_s(20, [this] { rotate(); return true; });
    on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return keys(e); });
    on(w, "realize", [this] { gdk_window_set_override_redirect(gtk_widget_get_window(widget()), false); });
    fit();
    folder = new model::Folder(uri_of(dir), [this](model::Folder *) { refresh(); });
    show_all();
    after(900, [this] { fit(); });                          // the menu bar and Dock have claimed their space by now
}

/* --- geometry */
void Desktop::rotate()                                      // Change picture every so often: the next one, or one at random.
{
    int64_t every = conf.whole("desktop", "rotate");
    if (every <= 0 || g_get_monotonic_time() - changed_at < every * 1000000) return;
    changed_at = g_get_monotonic_time();
    Str now = wallpaper::picture_path(), next = now.empty() ? "" : wallpaper::next_picture(now);
    if (!next.empty()) conf.set("desktop", "wallpaper", next);
}

/* Screen changes come in bursts, and GTK forgets a resize that is asked for while another is under way. */
void Desktop::settle(int tries)
{
    stop(settling);
    settling = after(tries == 6 ? 120 : 300, [this, tries] {
        settling = 0;
        GdkWindow *r = gdk_screen_get_root_window(screen), *me = gtk_widget_get_window(widget());
        fit();
        if (tries > 0 && me && (gdk_window_get_width(me) != gdk_window_get_width(r) || gdk_window_get_height(me) != gdk_window_get_height(r))) settle(tries - 1);
    });
}

static GdkMonitor *main_monitor() { GdkDisplay *d = gdk_display_get_default(); GdkMonitor *m = gdk_display_get_primary_monitor(d); return m ? m : gdk_display_get_monitor(d, 0); }

void Desktop::fit()
{
    int scale = gtk_widget_get_scale_factor(widget());
    GdkWindow *r = gdk_screen_get_root_window(screen);
    int width = gdk_window_get_width(r), height = gdk_window_get_height(r);
    gtk_widget_set_size_request(widget(), width, height); gtk_window_resize(w, width, height); gtk_window_move(w, 0, 0);
    GdkRectangle g;
    gdk_monitor_get_geometry(main_monitor(), &g);
    int x = g.x, y = g.y + 22, aw = g.width, ah = g.height - 22;
    auto areas = x11::longs(x11::root(), "_GTK_WORKAREAS_D0");
    if (!areas || areas->empty()) areas = x11::longs(x11::root(), "_NET_WORKAREA");
    for (size_t n = 0; areas && n + 3 < areas->size(); n += 4) {              // the Dock's edge, on the main screen
        auto at = [&](size_t k) { return (int)(long)(*areas)[n + k] / scale; };
        int x0 = std::max(x, at(0)), y0 = std::max(y, at(1)), x1 = std::min(x + aw, at(0) + at(2)), y1 = std::min(y + ah, at(1) + at(3));
        if (x1 - x0 > 200 && y1 - y0 > 200) { x = x0; y = y0; aw = x1 - x0; ah = y1 - y0; }
    }
    icons()->area = { x, y, aw, ah };
    paper = {};
    icons()->relayout();
}

/* --- the picture */
void Desktop::paint_background(cairo_t *cr, int width, int height)
{
    std::tuple key(wallpaper::picture_path(), conf.text("desktop", "mode"), conf.text("desktop", "color"), width, height, gtk_widget_get_scale_factor(widget()));
    if (!paper || paper_key != key) {
        paper_key = key;
        Surface s(gdk_window_create_similar_surface(gtk_widget_get_window(widget()), CAIRO_CONTENT_COLOR, width, height));
        Paint c(s);
        GdkRGBA col{};
        if (!gdk_rgba_parse(&col, std::get<2>(key).c_str())) gdk_rgba_parse(&col, "#2f5b9d");
        cairo_set_source_rgb(c, col.red, col.green, col.blue); cairo_paint(c);
        Ref<GdkPixbuf> pb;
        if (auto &p = std::get<0>(key); !p.empty()) {
            Err e;
            pb = own(gdk_pixbuf_new_from_file(p.c_str(), &e));
            if (pb) pb = own(gdk_pixbuf_apply_embedded_orientation(pb)); else printf("desktop picture: %s\n", e.text().c_str());
        }
        GdkDisplay *d = gdk_display_get_default();
        if (pb) for (int n = 0; n < gdk_display_get_n_monitors(d); n++) {
            GdkRectangle g;
            gdk_monitor_get_geometry(gdk_display_get_monitor(d, n), &g);
            wallpaper::paint_picture(c, pb, g.x, g.y, g.width, g.height, std::get<1>(key));
        }
        paper = s;
    }
    cairo_set_source_surface(cr, paper, 0, 0); cairo_paint(cr);
}

/* --- contents */
void Desktop::refresh()
{
    if (!folder) return;
    List items;
    if (conf.flag("desktop", "icons")) {
        if (conf.flag("desktop", "show_disks")) items = model::volumes();
        if (conf.flag("desktop", "show_home")) {
            auto h = own(g_file_new_for_path(home().c_str()));
            items.push_back(new Thing(take(g_file_get_uri(h)), g_get_user_name(), model::named_icon("user-home"), { .file = h, .kind = "Folder" }));
        }
        List files = folder->shown();
        if (conf.flag("desktop", "hide_desktop_files")) std::erase_if(files, [](auto &i) {                // but not one put there from Launchpad
            bool asked = i->app && G_IS_DESKTOP_APP_INFO(i->app.p) && g_desktop_app_info_get_boolean(G_DESKTOP_APP_INFO(i->app.p), "X-Cheetah-OnDesktop");
            return !asked && !i->is_dir && take(g_file_get_basename(i->file)).ends_with(".desktop");
        });
        for (auto &i : model::ordered(files)) items.push_back(i);
        for (auto &i : items) if (auto o = icons()->index.find(i->uri); o != icons()->index.end() && !i->real()) i->cache = icons()->items[o->second]->cache;           // keep pictures that were already drawn
    }
    view->set_items(items);
    adopt_positions();
    choose_later();
}

void Desktop::adopt_positions()                             // Once placed, an icon keeps its spot when others come and go.
{
    auto *c = icons();
    for (auto &[u, p] : Vec<std::pair<Str, Point>>(c->pos.row)) if (!c->fixed.has(u) || c->displaced(u)) c->put(u, p.x, p.y);
    c->settle(&dropped); dropped.clear();
    save_soon();
}

void Desktop::selection_changed() { if (!busy) busy = idle([this] { busy = 0; update_actions(); finder->selection_changed(this); }); }
void Desktop::select_later(const Strs &u, bool edit) { later = u; edit_later = edit; choose_later(); }

void Desktop::choose_later()
{
    Strs hit;
    for (auto &u : later) if (view->has(u)) hit.push_back(u);
    if (hit.empty()) return;
    later.clear();
    view->select(hit);
    if (!std::exchange(edit_later, false)) return;
    if (List i = view->selected(); !i.empty()) idle([v = view, i = i[0]] { v->start_edit(i); });
}

void Desktop::land(Strs u, Thing *item, GdkDragAction action, const Point *at, const Str &where)
{
    if (at && !item) {                                      // new things land where they were let go
        auto *c = icons();
        for (int n = 0; n < (int)u.size(); n++) {
            Str name = take(g_file_get_basename(own(g_file_new_for_uri(u[n].c_str()))));
            Str fresh = take(g_file_get_uri(own(g_file_get_child(own(g_file_new_for_path(dir.c_str())), name.empty() ? "x" : name.c_str()))));
            dropped.insert(fresh);
            c->fixed.set(fresh, { (int)nearest(c->area[0] + c->area[2] - (at->x - c->cw / 2.) + n / 6 * c->cw), (int)nearest(at->y - c->area[1] - c->size / 2. + n % 6 * c->ch) });
        }
    }
    Finding::land(u, item, action, at, where);
}

void Desktop::renamed(const Str &old, const Str &fresh)
{
    auto &f = icons()->fixed;
    if (Cell *c = f.get(old)) { Cell x = *c; f.erase(old); f.set(fresh, x); }
    save_soon(); select_later({ fresh });
}

void Desktop::go(const Str &uri, bool) { finder->open_folder(uri); }

void Desktop::conf_changed()
{
    auto *c = icons();
    bool was = c->grid;
    c->grid = conf.flag("desktop", "grid"); set_state("grid", c->grid);
    refresh();
    if (c->grid && !was) { c->settle(); save_soon(); }
    c->redraw();
    std::tuple now(conf.text("dock", "position"), conf.whole("dock", "size"), conf.flag("dock", "autohide"));
    if (dock != now) { dock = now; after(1200, [this] { fit(); }); }
}

/* --- positions */
static Str positions() { return path_join(user_config(), "cheetah", "desktop.json"); }

void Desktop::load_positions()
{
    Ordered<Cell> f;
    try {
        for (auto &[k, v] : Json::parse(read_file(positions())).dict) { if (v.list.size() < 2 || !v.list[0].number() || !v.list[1].number()) return; f.set(k, { (int)v.list[0].whole(), (int)v.list[1].whole() }); }
    } catch (const Trouble &) { return; }
    icons()->fixed = f;
}

void Desktop::save_soon() { if (!saving) saving = after(800, [this] { save(); }); }

void Desktop::save()
{
    saving = 0;
    auto *c = icons();
    Ordered<Cell> keep;
    Json j = Json::object();
    Str mine = uri_of(dir) + "/";
    for (auto &[u, p] : c->fixed.row) if (c->has(u) || folder->items.get(u) || !u.starts_with(mine)) { keep.set(u, p); j.dict.emplace_back(u, Json::array({ p.first, p.second })); }
    c->fixed = keep;
    Str f = positions();
    try { make_dirs(dir_name(f)); write_file(f + ".new", j.dump(-1, true)); if (::rename((f + ".new").c_str(), f.c_str())) os_error(errno); }
    catch (const Trouble &e) { printf("desktop positions: %s\n", e.what()); }
}

/* --- actions */
Items Desktop::view_entries() { return { { "Clean Up", "win.clean-up" }, { "Snap to Grid", "win.grid" }, { "Show View Options", "win.view-options" }, { "Change Desktop Picture…", "win.change-picture" } }; }

bool Desktop::keys(GdkEventKey *e)
{
    GtkWidget *f = gtk_window_get_focus(w);
    if (f && GTK_IS_ENTRY(f)) return false;
    if (quick_key(e)) return true;
    guint mod = e->state & gtk_accelerator_get_default_mod_mask();
    if (e->keyval == GDK_KEY_Delete && mod == GDK_SHIFT_MASK) { act_delete(); return true; }
    if (e->keyval == GDK_KEY_Delete && !mod) { act_trash(); return true; }
    return false;
}
G_GNUC_END_IGNORE_DEPRECATIONS
}
