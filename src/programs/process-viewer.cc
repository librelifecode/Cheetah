/* Process Viewer: what is running and how much of the computer it uses. */
#include "appdb.h"
#include "procs.h"

#include <deque>
#include <csignal>
#include <unistd.h>

static const int CPUS = std::max(1L, sysconf(_SC_NPROCESSORS_ONLN));
static Str state_name(const Str &s)
{
    static const std::map<Str, Str> STATES{ { "R", "Running" }, { "S", "Sleeping" }, { "D", "Waiting for disk" }, { "T", "Stopped" }, { "t", "Traced" }, { "Z", "Ended" }, { "I", "Idle" } };
    auto i = STATES.find(s);
    return i == STATES.end() ? s : i->second;
}

/* An LCD strip of the last two minutes. */
struct Graph {
    static constexpr size_t MOST = 120;
    GtkWidget *w = mk(GTK_TYPE_DRAWING_AREA, { { "hexpand", true } });
    Str title, text;
    std::deque<double> v;

    explicit Graph(const char *t) : title(t) { gtk_widget_set_size_request(w, 120, 46); on(w, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); }); }
    void add(double x, const Str &t) { v.push_back(x); if (v.size() > MOST) v.pop_front(); text = t; gtk_widget_queue_draw(w); }

    void draw(cairo_t *cr)
    {
        int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
        { Gradient g(0, 0, 0, H); g.stop(0, .10, .13, .19).stop(1, .20, .25, .34).use(cr); cairo_rectangle(cr, 0, 0, W, H); cairo_fill(cr); }
        cairo_set_source_rgba(cr, 1, 1, 1, .10); cairo_set_line_width(cr, 1);
        for (double y : { .25, .5, .75 }) { cairo_move_to(cr, 0, (int)(H * y) + .5); cairo_line_to(cr, W, (int)(H * y) + .5); }
        cairo_stroke(cr);
        if (!v.empty()) {
            double st = (double)W / (MOST - 1), x0 = W - st * (v.size() - 1);
            cairo_move_to(cr, x0, H);
            for (size_t n = 0; n < v.size(); n++) cairo_line_to(cr, x0 + n * st, H - 1 - v[n] * (H - 4));
            cairo_line_to(cr, W, H); cairo_close_path(cr);
            RGB c = accent_rgb(), top;
            for (int k = 0; k < 3; k++) top[k] = std::min(1., c[k] + .45);
            Gradient g(0, 0, 0, H); g.stop(0, top, .95).stop(1, c, .75).use(cr); cairo_fill(cr);
        }
        cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD); cairo_set_font_size(cr, 9.5); cairo_set_source_rgba(cr, 1, 1, 1, .92); cairo_move_to(cr, 6, 13); cairo_show_text(cr, title.c_str());
        cairo_text_extents_t e;
        cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL); cairo_text_extents(cr, text.c_str(), &e); cairo_move_to(cr, W - e.x_advance - 6, 13); cairo_show_text(cr, text.c_str());
        cairo_set_source_rgba(cr, 0, 0, 0, .6); cairo_rectangle(cr, .5, .5, W - 1, H - 1); cairo_stroke(cr);
    }
};

/* the columns of the store */
enum { PID, NAME, USER, STATE, CPU, CPU_T, RSS, RSS_T, ICON, SHOW, CMD, COLUMNS };

struct Viewer : Window {
    using Told = std::tuple<Str, Str, Str, int64_t, bool>;          // name, state, processor, memory in steps, shown
    std::map<int, Proc> procs;
    std::map<int, GtkTreeIter> rows;                                // those of a list store stay good
    std::map<int, Told> told;
    Total last = total_time();
    guint timer = 0;
    bool asleep = false;
    Str which = conf.text("processes", "show", "mine");
    GtkWidget *pick, *find, *tree, *count, *end;
    Ref<GtkListStore> store;
    Ref<GtkTreeModel> model;
    Graph cpu{ "Processor" }, ram{ "Memory" };

    explicit Viewer(App *app) : Window(app, "Process Listing", 640, 480)
    {
        act_text("rate", std::to_string(conf.whole("processes", "rate", 2)), [this](Str v) { rate(v); });
        act_text("show", which, [this](Str v) { set_show(v); });
        act("refresh", [this] { refresh(); }); act("find", [this] { gtk_widget_grab_focus(find); });
        act("quit-process", [this] { quit_process(); }); act("inspect", [this] { inspect(); });
        act("pause", [this] { send(chosen(), SIGSTOP); }); act("resume", [this] { send(chosen(), SIGCONT); });
        pick = mk(GTK_TYPE_COMBO_BOX_TEXT);
        for (auto [k, t] : { std::pair{ "mine", "My Processes" }, { "apps", "Applications" }, { "active", "Active Processes" }, { "admin", "Administrator Processes" }, { "all", "All Processes" } }) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(pick), k, t);
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(pick), which.c_str()); on(pick, "changed", [this] { set_show(picked()); });
        find = mk(GTK_TYPE_SEARCH_ENTRY, { { "placeholder-text", "Find" }, { "width-chars", 16 } }); on(find, "changed", [this] { filter(); });
        pack(box, hbox({ label("Show:"), pick, nullptr, find }, { .margin = 10 }));
        GType types[COLUMNS] = { G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_DOUBLE, G_TYPE_STRING, G_TYPE_DOUBLE, G_TYPE_STRING, G_TYPE_ICON, G_TYPE_BOOLEAN, G_TYPE_STRING };
        store = own(gtk_list_store_newv(COLUMNS, types));
        auto flt = own(gtk_tree_model_filter_new(GTK_TREE_MODEL(store.p), nullptr)); gtk_tree_model_filter_set_visible_column(GTK_TREE_MODEL_FILTER(flt.p), SHOW);
        model = own(gtk_tree_model_sort_new_with_model(flt));
        tree = mk(GTK_TYPE_TREE_VIEW, { { "model", model.p }, { "enable-search", false }, { "tooltip-column", -1 } });
        GtkTreeView *t = GTK_TREE_VIEW(tree);
        GtkTreeSelection *sel = gtk_tree_view_get_selection(t);
        gtk_tree_selection_set_mode(sel, GTK_SELECTION_MULTIPLE); on(sel, "changed", [this] { selected(); });
        const struct { const char *title; int col, sort, w; bool right; } COLS[] = { { "Name", NAME, NAME, 170, false }, { "User", USER, USER, 80, false }, { "Status", STATE, STATE, 90, false }, { "% CPU", CPU_T, CPU, 62, true }, { "Memory", RSS_T, RSS, 74, true }, { "Process ID", PID, PID, 98, true } };
        for (auto &d : COLS) {
            GtkTreeViewColumn *c = gtk_tree_view_column_new();
            gtk_tree_view_column_set_title(c, d.title);
            if (d.col == NAME) { auto *p = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_PIXBUF, { { "xpad", 3 } }); gtk_tree_view_column_pack_start(c, p, false); gtk_tree_view_column_add_attribute(c, p, "gicon", ICON); gtk_tree_view_column_set_expand(c, true); }
            auto *r = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_TEXT, { { "xalign", d.right ? 1. : 0. }, { "ellipsize", PANGO_ELLIPSIZE_END } }); gtk_tree_view_column_pack_start(c, r, true); gtk_tree_view_column_add_attribute(c, r, "text", d.col);
            gtk_tree_view_column_set_sizing(c, GTK_TREE_VIEW_COLUMN_FIXED); gtk_tree_view_column_set_fixed_width(c, d.w); gtk_tree_view_column_set_resizable(c, true); gtk_tree_view_column_set_sort_column_id(c, d.sort); gtk_tree_view_column_set_alignment(c, d.right); gtk_tree_view_append_column(t, c);
        }
        gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(model.p), CPU, GTK_SORT_DESCENDING);
        on(t, "row-activated", [this] { inspect(); }); on(t, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return press(e); });
        on(t, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { if (e->keyval != GDK_KEY_Delete) return false; quit_process(); return true; });
        pack(box, scrolled(tree), true);
        count = label("", "aqua-small");
        end = button("Quit Process…", [this] { quit_process(); });
        pack(box, vbox({ hbox({ X(cpu.w), X(ram.w) }, { .spacing = 8 }), hbox({ count, nullptr, end }) }, { .spacing = 8, .margin = 10 }));
        on(w, "window-state-event", [this](GtkWidget *, GdkEventWindowState *e) { stated(e); });
        show_all(); refresh(); rate(std::to_string(conf.whole("processes", "rate", 2))); selected(); gtk_widget_grab_focus(tree);
        soon(500);
    }
    void destroyed() override { stop(timer); }
    void soon(int ms) { after(ms, [me = Keep<Viewer>(this)] { if (!me->gone && gtk_widget_get_realized(me->widget())) me->refresh(); }); }
    Str picked() { const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(pick)); return id ? id : ""; }

    /* --- sampling */
    void stated(GdkEventWindowState *e)                             // nobody looks at a minimized window, so it does not count either
    {
        bool was = asleep; asleep = e->new_window_state & GDK_WINDOW_STATE_ICONIFIED;
        if (was && !asleep) refresh();
    }

    void refresh()
    {
        if (asleep) return;
        Total t = total_time();
        double span = std::max<int64_t>(1, t.now - last.now), busy = t.now > last.now ? 1 - (t.idle - last.idle) / span : 0;
        last = t;
        std::map<int, Proc> old;
        old.swap(procs);
        Vec<int> order;
        for (auto &n : list_dir("/proc")) {
            if (!all_digits(n)) continue;
            int pid = atoi(n.c_str());
            auto q = old.find(pid);
            const Proc *was = q == old.end() ? nullptr : &q->second;
            try {
                Proc p(pid, was);
                if (was && was->start == p.start) p.cpu = std::max(0., (double)(p.ticks - was->ticks) * CPUS * 100 / span);
                procs.emplace(pid, std::move(p)); order.push_back(pid);
            } catch (const Trouble &) {}
        }
        auto windows = window_pids();
        for (auto i = rows.begin(); i != rows.end();) if (procs.count(i->first)) ++i; else { GtkTreeIter it = i->second; told.erase(i->first); i = rows.erase(i); gtk_list_store_remove(store, &it); }
        for (int pid : order) {
            const Proc &p = procs.at(pid);
            bool show = wanted(p, windows);
            Str share = fmt("%.1f", p.cpu), size = p.rss ? human_size(p.rss) : "--", status = state_name(p.state);
            Told fresh{ p.name, p.state, share, p.rss >> 16, show };
            auto i = rows.find(pid);
            if (i != rows.end() && told[pid] == fresh) continue;
            told[pid] = fresh;
            if (i == rows.end()) {
                GtkTreeIter it;
                gtk_list_store_insert_with_values(store, &it, -1, PID, pid, NAME, p.name.c_str(), USER, p.user.c_str(), STATE, status.c_str(), CPU, p.cpu, CPU_T, share.c_str(), RSS, (double)p.rss, RSS_T, size.c_str(), ICON, icon_for(p).p, SHOW, (gboolean)show, CMD, (p.cmd.empty() ? p.name : p.cmd).c_str(), -1);
                rows.emplace(pid, it);
            } else {
                GtkTreeIter it = i->second;
                gtk_list_store_set(store, &it, NAME, p.name.c_str(), STATE, status.c_str(), CPU, p.cpu, CPU_T, share.c_str(), RSS, (double)p.rss, RSS_T, size.c_str(), SHOW, (gboolean)show, -1);
            }
        }
        Memory m = mem();
        cpu.add(std::min(1., std::max(0., busy)), fmt("%d%%", nearest(busy * 100))); ram.add((double)m.used / m.total, fmt("%s of %s", human_size(m.used), human_size(m.total)));
        set_label(count, fmt("%d of %d processes%s", gtk_tree_model_iter_n_children(model, nullptr), procs.size(), m.swap ? fmt(", swap %s of %s", human_size(m.swap_used), human_size(m.swap)) : Str()));
    }

    std::set<int> window_pids()
    {
        std::set<int> out;
        if (which == "apps") if (auto all = x11::longs(x11::root(), "_NET_CLIENT_LIST")) for (auto win : *all) if (auto pids = x11::longs(win, "_NET_WM_PID")) out.insert(pids->begin(), pids->end());
        return out;
    }

    Ref<GIcon> icon_for(const Proc &p)
    {
        GAppInfo *a = appdb::db().match(p.name);
        if (!a) a = appdb::db().match(base_name(partition(p.cmd, " ").a));
        GIcon *icon = a ? g_app_info_get_icon(a) : nullptr;
        return icon ? Ref<GIcon>(icon) : own(g_themed_icon_new("application-x-executable"));
    }

    bool wanted(const Proc &p, const std::set<int> &windows)
    {
        bool ok = which == "all" || (which == "mine" && p.uid == getuid()) || (which == "admin" && p.uid == 0) || (which == "active" && p.cpu > .05) || (which == "apps" && windows.count(p.pid));
        if (!ok) return false;
        Str t = strip(fold(entry_text(find)));
        return t.empty() || ::has(fold(p.name), t) || ::has(fold(p.cmd), t) || t == std::to_string(p.pid);
    }

    void filter()
    {
        auto ws = window_pids();
        for (auto &[pid, it] : rows) {
            bool show = wanted(procs.at(pid), ws);
            bool &was = std::get<4>(told[pid]);
            if (show != was) { was = show; GtkTreeIter i = it; gtk_list_store_set(store, &i, SHOW, (gboolean)show, -1); }
        }
    }

    void set_show(const Str &k)
    {
        which = k; conf.set("processes", "show", k); set_state("show", k);
        if (picked() != k) gtk_combo_box_set_active_id(GTK_COMBO_BOX(pick), k.c_str());
        filter();
    }

    void rate(const Str &v)
    {
        stop(timer);
        int n = to_int(v).value_or(0);
        if (n != conf.whole("processes", "rate", 2)) conf.set("processes", "rate", n);
        if (n) timer = after_s(n, [this] { refresh(); return true; });
    }

    /* --- acting on processes */
    Vec<Proc> chosen()
    {
        Vec<Proc> out;
        GList *l = gtk_tree_selection_get_selected_rows(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), nullptr);
        for (GList *i = l; i; i = i->next) {
            GtkTreeIter it;
            int pid = 0;
            if (!gtk_tree_model_get_iter(model, &it, (GtkTreePath *)i->data)) continue;
            gtk_tree_model_get(model, &it, PID, &pid, -1);
            if (auto p = procs.find(pid); p != procs.end()) out.push_back(p->second);
        }
        g_list_free_full(l, (GDestroyNotify)gtk_tree_path_free);
        return out;
    }

    void selected()
    {
        bool any = !chosen().empty(); gtk_widget_set_sensitive(end, any);
        for (auto *n : { "quit-process", "inspect", "pause", "resume" }) enable(n, any);
    }

    void quit_process()
    {
        auto ps = chosen();
        if (ps.empty()) return;
        Str what = ps.size() == 1 ? "“" + ps[0].name + "”" : fmt("these %d processes", ps.size());
        bool system = std::any_of(ps.begin(), ps.end(), [](auto &p) { return p.uid < 1000; });
        alert(this, fmt("Do you really want to quit %s?", what), Str("You will lose any changes you have not saved.") + (system ? " This one belongs to the system, and ending it can stop the computer from working." : ""),
              { .buttons = { "Force Quit", "Cancel", "Quit" }, .icon = "cheetah-force-quit", .def = "Quit" }, [me = Keep<Viewer>(this), ps](Str b) { if (b == "Quit") me->send(ps, SIGTERM); else if (b == "Force Quit") me->send(ps, SIGKILL); });
    }

    void send(const Vec<Proc> &ps, int sig)
    {
        Strs foreign;
        for (auto &p : ps) {
            try { if (Proc(p.pid).start != p.start) continue; }     // the number now belongs to something else
            catch (const Trouble &e) { if (e.code == G_FILE_ERROR_ACCES || e.code == G_FILE_ERROR_PERM) foreign.push_back(std::to_string(p.pid)); continue; }
            if (kill(p.pid, sig) && errno == EPERM) foreign.push_back(std::to_string(p.pid));
        }
        if (!foreign.empty()) {
            Strs argv{ "pkexec", "kill", fmt("-%d", sig) };
            argv.insert(argv.end(), foreign.begin(), foreign.end());
            run_async(argv, [me = Keep<Viewer>(this)](int st, Str, Str e) { if (st != 0 && st != 126 && st != 127) alert(me->gone ? Parent(nullptr) : Parent(me.p), "The process could not be ended.", e); });
        }
        soon(400);
    }

    void inspect()
    {
        auto ps = chosen();
        if (ps.empty()) return;
        const Proc &p = ps[0];
        GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 8 }, { "row-spacing", 5 } });
        auto parent = procs.find(p.ppid);
        int64_t seconds = p.ticks / sysconf(_SC_CLK_TCK);
        int n = 0;
        for (auto &[k, v] : Vec<std::pair<Str, Str>>{ { "Command", p.cmd.empty() ? p.name : p.cmd }, { "Process ID", std::to_string(p.pid) }, { "Started by", parent != procs.end() ? fmt("%s (%d)", parent->second.name, p.ppid) : std::to_string(p.ppid) }, { "User", p.user }, { "Status", state_name(p.state) },
                                                       { "Memory", human_size(p.rss) }, { "Threads", std::to_string(p.threads) }, { "Priority", std::to_string(p.nice) }, { "CPU time", fmt("%d:%02d", seconds / 60, seconds % 60) } }) {
            gtk_grid_attach(GTK_GRID(g), label(k + ":", "aqua-small", { .x = 1, .y = 0 }), 0, n, 1, 1);
            GtkWidget *l = label(cut(v, 0, 600), "aqua-small", { .wrap = true, .select = true, .max = 48 }); gtk_label_set_line_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR); gtk_widget_set_can_focus(l, false); gtk_grid_attach(GTK_GRID(g), l, 1, n++, 1, 1);
        }
        alert(this, p.name, "", { .icon = "cheetah-process-viewer", .extra = g });
    }

    bool press(GdkEventButton *e)
    {
        if (e->button != 3) return false;
        GtkTreePath *path = nullptr;
        if (!gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(tree), (int)e->x, (int)e->y, &path, nullptr, nullptr, nullptr)) return true;
        if (!gtk_tree_selection_path_is_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), path)) gtk_tree_view_set_cursor(GTK_TREE_VIEW(tree), path, nullptr, false);
        gtk_tree_path_free(path);
        popup(widget(), { { "Show Details", "win.inspect" }, nullptr, { "Pause", "win.pause" }, { "Resume", "win.resume" }, nullptr, { "Quit Process…", "win.quit-process" } }, e);
        return true;
    }
};

struct ProcessViewer : App {
    ProcessViewer() { ident = "org.cheetah.ProcessViewer"; name = "Process Viewer"; icon = "cheetah-process-viewer"; blurb = "Shows what is running."; help_topic = "apps"; create(); }
    Items menus() override
    {
        return { { "File", Items{ { "Close", "win.close", "<Primary>w" } } }, { "Edit", Items{ { "Find", "win.find", "<Primary>f" }, { "Select All", "win.select-all", "<Primary>a" } } },
                 { "Processes", Items{ { "Show Details", "win.inspect", "<Primary>i" }, nullptr, { "Pause", "win.pause" }, { "Resume", "win.resume" }, nullptr, { "Quit Process…", "win.quit-process", "<Primary><Shift>q" }, nullptr, { "Refresh Now", "win.refresh", "<Primary>r" },
                                  { "Refresh Every", Items{ { "Second", "win.rate::1" }, { "2 Seconds", "win.rate::2" }, { "5 Seconds", "win.rate::5" }, nullptr, { "Never", "win.rate::0" } } } } }, ::WINDOW, HELP };
    }
    void activate() override { auto v = windows(); gtk_window_present(v.empty() ? (new Viewer(this))->w : v[0]); }
};

PROGRAM(ProcessViewer)
