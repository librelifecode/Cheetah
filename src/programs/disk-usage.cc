/* Disk Usage: what takes up the room on a disk, as rings, boxes or bubbles beside a list. */
#include "diskscan.h"
#include "ui.h"

#include <sys/statvfs.h>
#include <thread>

using disk::Node;
using disk::Shape;

static Str amount(uint64_t n) { return human_size((double)n); }
static Str count_of(uint64_t n) { return grouped((int64_t)n) + (n == 1 ? " file" : " files"); }
static Str percent(uint64_t part, uint64_t whole)
{
    double p = whole ? 100. * part / whole : 0;
    return p && p < .1 ? Str("<0.1%") : fmt(p < 10 ? "%.1f%%" : "%.0f%%", p);
}

/* how full the disk is on which a folder lies */
static bool room(const Str &path, uint64_t &used, uint64_t &free, uint64_t &whole)
{
    struct statvfs s;
    if (statvfs(path.c_str(), &s) || !s.f_blocks) return false;
    whole = (uint64_t)s.f_blocks * s.f_frsize; free = (uint64_t)s.f_bavail * s.f_frsize; used = whole - (uint64_t)s.f_bfree * s.f_frsize;
    return true;
}

static const RGB KIND_COLOURS[disk::KINDS] = { { .96, .62, .22 }, { .84, .36, .66 }, { .55, .45, .88 }, { .28, .60, .92 }, { .76, .60, .40 }, { .33, .72, .47 }, { .62, .66, .73 } };

static RGB wheel(double turn, int level)
{
    double h = std::fmod(turn * .92 + .56, 1.) * 6, s = std::max(.45, .78 - level * .09), v = std::min(.98, (dark() ? .82 : .90) + level * .03);
    int i = (int)h;
    double f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    switch (i % 6) { case 0: return { v, t, p }; case 1: return { q, v, p }; case 2: return { p, v, t }; case 3: return { p, q, v }; case 4: return { t, p, v }; default: return { v, p, q }; }
}

static std::atomic<int> readers{ 0 };      // threads that read; the program ends after them

struct Scanning {                           // shared with the thread, which may outlast the window
    disk::Progress progress;
    std::unique_ptr<Node> found;
    std::atomic<bool> done{ false };
};

enum { ICON, NAME, PART, SIZE, NODE, KIND, COLUMNS };
enum Tab { FOLDER, LARGEST, BY_KIND };

struct Usage : Window {
    std::unique_ptr<Node> top;              // all that was read
    Node *here = nullptr;                   // the folder shown
    Node *over = nullptr, *marked = nullptr;            // under the pointer, chosen in the list
    int mark_kind = -1;
    Vec<Node *> back;
    std::shared_ptr<Scanning> job;
    guint poll = 0, tick = 0;
    disk::Shapes shapes;
    Str view = conf.text("diskusage", "view", "rings"), colour = conf.text("diskusage", "colour", "folder"), root;
    Tab tab = FOLDER;
    double begun = 0;                       // of the movement from one folder to another
    double from_x = 0, from_y = 0, from_w = 0, from_h = 0;
    bool filling = false, trashed = false;

    GtkWidget *pages, *places, *crumbs, *chart, *list, *status, *counted, *at_label, *spinner, *empty_btn, *space_bar;
    GtkWidget *tabs[3], *views[3];
    Ref<GtkListStore> store;
    BigButton back_btn, up_btn, scan_btn;

    Usage(App *app, const Str &path) : Window(app, "Disk Usage", 940, 620)
    {
        css("button.du-crumb { padding: 1px 7px; min-height: 0; } .du-place { padding: 8px 12px; } .du-places progressbar trough, .du-places progressbar progress { min-height: 9px; }");
        act_text("view", view, [this](Str v) { set_look(v); });
        act_text("colour", colour, [this](Str v) { colour = v; conf.set("diskusage", "colour", v); set_state("colour", v); redraw(); fill(); });
        act_flag("other-disks", conf.flag("diskusage", "other_disks"), [this](bool on) { conf.set("diskusage", "other_disks", on); set_state("other-disks", on); if (top) start(root); });
        act("open", [this] { choose(); }); act("rescan", [this] { if (!root.empty()) start(root); });
        act("back", [this] { go_back(); }); act("up", [this] { up(); }); act("home", [this] { start(::home()); }); act("places", [this] { show_places(); });
        act("open-item", [this] { open_item(); }); act("reveal", [this] { reveal(); }); act("trash", [this] { trash(); });

        Toolbar *t = add_toolbar();
        back_btn = t->tool("go-previous", "Back", [this] { go_back(); });
        up_btn = t->tool("go-up", "Up", [this] { up(); });
        t->space(false, true);
        t->tool("computer", "Disks", [this] { show_places(); });
        t->tool("folder", "Open", [this] { choose(); });
        scan_btn = t->tool("view-refresh", "Rescan", [this] { if (!root.empty()) start(root); });
        t->space();
        GtkWidget *looks = switcher(views, { "Rings", "Boxes", "Bubbles" }, [this](int i) { static const char *const V[] = { "rings", "boxes", "bubbles" }; set_look(V[i]); });
        t->add(looks, "View");
        GtkWidget *by = mk(GTK_TYPE_COMBO_BOX_TEXT);
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(by), "folder", "Folders");
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(by), "kind", "Kinds of file");
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(by), colour.c_str());
        on(by, "changed", [this, by] { const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(by)); if (id && colour != id) { colour = id; conf.set("diskusage", "colour", colour); set_state("colour", colour); redraw(); fill(); } });
        t->add(by, "Colour by");

        pages = mk(GTK_TYPE_STACK);
        pack(box, pages, true);

        /* the disks and folders to begin with */
        places = vbox({}, { .spacing = 4, .margin = 24 }); style(places, "du-places");
        gtk_stack_add_named(GTK_STACK(pages), scrolled(places), "places");

        /* while it reads */
        spinner = mk(GTK_TYPE_SPINNER, { { "halign", GTK_ALIGN_CENTER } }); gtk_widget_set_size_request(spinner, 48, 48);
        counted = label("", "title-2", { .x = .5 });
        at_label = label("", "aqua-small", { .x = .5, .max = 70, .width = 70, .ellipsize = PANGO_ELLIPSIZE_MIDDLE });
        GtkWidget *stop_btn = button("Stop", [this] { cancel(); }); gtk_widget_set_halign(stop_btn, GTK_ALIGN_CENTER);
        GtkWidget *wait = vbox({ spinner, counted, at_label, stop_btn }, { .spacing = 12 });
        gtk_widget_set_valign(wait, GTK_ALIGN_CENTER);
        gtk_stack_add_named(GTK_STACK(pages), wait, "reading");

        /* what was found */
        crumbs = hbox({}, { .spacing = 0, .margin = 4 });
        chart = mk(GTK_TYPE_DRAWING_AREA, { { "hexpand", true }, { "vexpand", true }, { "can-focus", true } });
        gtk_widget_set_size_request(chart, 300, 260);
        gtk_widget_add_events(chart, GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
        on(chart, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); });
        on(chart, "motion-notify-event", [this](GtkWidget *, GdkEventMotion *e) { point(e->x, e->y); return false; });
        on(chart, "leave-notify-event", [this] { if (over) { over = nullptr; redraw(); say(); } });
        on(chart, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return press(e); });

        store = own(gtk_list_store_new(COLUMNS, G_TYPE_ICON, G_TYPE_STRING, G_TYPE_INT, G_TYPE_STRING, G_TYPE_POINTER, G_TYPE_INT));
        list = mk(GTK_TYPE_TREE_VIEW, { { "model", store.p }, { "headers-visible", false }, { "enable-search", false }, { "tooltip-column", -1 } });
        GtkTreeViewColumn *c = gtk_tree_view_column_new();
        auto *pic = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_PIXBUF, { { "xpad", 3 } });
        gtk_tree_view_column_pack_start(c, pic, false); gtk_tree_view_column_add_attribute(c, pic, "gicon", ICON);
        auto *text = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_TEXT, { { "ellipsize", PANGO_ELLIPSIZE_MIDDLE } });
        gtk_tree_view_column_pack_start(c, text, true); gtk_tree_view_column_add_attribute(c, text, "text", NAME);
        gtk_tree_view_column_set_expand(c, true); gtk_tree_view_column_set_sizing(c, GTK_TREE_VIEW_COLUMN_FIXED); gtk_tree_view_column_set_fixed_width(c, 180);
        gtk_tree_view_append_column(GTK_TREE_VIEW(list), c);
        auto *bar = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_PROGRESS, {});
        GtkTreeViewColumn *s = gtk_tree_view_column_new_with_attributes("Size", bar, "value", PART, "text", SIZE, nullptr);
        gtk_tree_view_column_set_sizing(s, GTK_TREE_VIEW_COLUMN_FIXED); gtk_tree_view_column_set_fixed_width(s, 110);
        gtk_tree_view_append_column(GTK_TREE_VIEW(list), s);
        on(gtk_tree_view_get_selection(GTK_TREE_VIEW(list)), "changed", [this] { chose(); });
        on(list, "row-activated", [this] { open_item(); });
        on(list, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return list_press(e); });

        GtkWidget *which = switcher(tabs, { "This Folder", "Largest Files", "Kinds" }, [this](int i) { tab = (Tab)i; mark_kind = -1; marked = nullptr; fill(); redraw(); });
        gtk_widget_set_halign(which, GTK_ALIGN_CENTER); margins(which, -1, -1, 4, 4);
        GtkWidget *side = vbox({ which, X(scrolled(list, { .h = GTK_POLICY_NEVER })) }, { .spacing = 0 });
        gtk_widget_set_size_request(side, 320, -1);
        GtkWidget *panes = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_paned_pack1(GTK_PANED(panes), chart, true, false);
        gtk_paned_pack2(GTK_PANED(panes), side, false, false);
        gtk_stack_add_named(GTK_STACK(pages), vbox({ crumbs, X(panes) }, { .spacing = 0 }), "found");

        status = label("", "aqua-small", { .x = 0, .ellipsize = PANGO_ELLIPSIZE_MIDDLE });
        space_bar = mk(GTK_TYPE_PROGRESS_BAR, { { "valign", GTK_ALIGN_CENTER }, { "show-text", true } }); gtk_widget_set_no_show_all(space_bar, true);
        empty_btn = button("Empty Trash…", [this] { spawn({ "cheetah-finder", "--empty-trash" }); }); style(empty_btn, "small"); gtk_widget_set_no_show_all(empty_btn, true);
        GtkWidget *foot = hbox({ X(status), empty_btn, space_bar }, { .spacing = 10, .margin = 5 });
        margins(foot, 6, 18, -1, -1);
        pack(box, foot);

        takes_files(widget(), [this](Strs p) { if (!p.empty() && is_dir(p[0])) start(p[0]); });
        on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) {
            if (!top || !here) return false;
            if (e->keyval == GDK_KEY_BackSpace) { up(); return true; }
            if (e->keyval == GDK_KEY_Delete) { trash(); return true; }
            return false;
        });
        for (int i = 0; i < 3; i++) if (view == (i == 0 ? "rings" : i == 1 ? "boxes" : "bubbles")) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(views[i]), true);
        show_all();
        if (path.empty()) show_places(); else start(path);
    }
    void destroyed() override { if (job) job->progress.stop = true; job.reset(); stop(poll); if (tick) tick = 0; }

    static GtkWidget *switcher(GtkWidget **buttons, const Strs &names, std::function<void(int)> fn)
    {
        GtkWidget *b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0); style(b, "linked");
        for (size_t i = 0; i < names.size(); i++) {
            GtkWidget *r = gtk_radio_button_new_with_label_from_widget(i ? GTK_RADIO_BUTTON(buttons[0]) : nullptr, names[i].c_str());
            gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(r), false);
            gtk_widget_set_can_focus(r, false);
            buttons[i] = r;
            pack(b, r);
            on(r, "toggled", [r, fn, i] { if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(r))) fn((int)i); });
        }
        return b;
    }

    /* --- beginning */
    void place(const char *icon, const Str &name, const Str &path)
    {
        uint64_t used = 0, free = 0, whole = 0;
        bool known = room(path, used, free, whole);
        GtkWidget *bar = mk(GTK_TYPE_PROGRESS_BAR, { { "fraction", known ? (double)used / whole : 0. } });
        GtkWidget *about = label(known ? fmt("%s free of %s on its disk", amount(free), amount(whole)) : path, "aqua-small", { .ellipsize = PANGO_ELLIPSIZE_END });
        GtkWidget *b = mk(GTK_TYPE_BUTTON);
        style(b, "du-place");
        gtk_container_add(GTK_CONTAINER(b), hbox({ themed_icon(icon, 40), X(vbox({ label(name, "aqua-strong", { .ellipsize = PANGO_ELLIPSIZE_END }), bar, about }, { .spacing = 3 })) }, { .spacing = 14 }));
        on(b, "clicked", [this, path] { start(path); });
        pack(places, b);
    }

    void show_places()
    {
        cancel(false);
        forget();
        clear(places);
        pack(places, label("What would you like to look at?", "title-2"), false, 6);
        place("user-home", "Home", ::home());
        place("computer", "Whole Computer", "/");
        std::set<Str> seen{ "/", ::home() };
        GList *mounts = g_volume_monitor_get_mounts(g_volume_monitor_get());
        for (GList *l = mounts; l; l = l->next) {
            GMount *m = G_MOUNT(l->data);
            auto f = own(g_mount_get_root(m));
            Str path = take(g_file_get_path(f));
            if (!path.empty() && seen.insert(path).second) place("drive-harddisk", take(g_mount_get_name(m)), path);
        }
        g_list_free_full(mounts, g_object_unref);
        GtkWidget *other = button("Choose a Folder…", [this] { choose(); }); gtk_widget_set_halign(other, GTK_ALIGN_START);
        pack(places, other, false, 8);
        pack(places, label("You can also drop a folder on this window.", "aqua-small dim-label"));
        gtk_widget_show_all(places);
        gtk_stack_set_visible_child_name(GTK_STACK(pages), "places");
        set_label(status, ""); show(space_bar, false); show(empty_btn, false);
        title("Disk Usage");
        sensitive();
    }

    void choose() { file_dialog(this, { .title = "Look at a Folder", .folder = root.empty() ? ::home() : root, .folders = true }, [this](Str p) { start(p); }); }

    /* --- reading */
    void start(const Str &path)
    {
        cancel(false);
        Str at = here ? here->path() : "";
        forget();
        root = abs_path(path);
        job = std::make_shared<Scanning>();
        bool others = conf.flag("diskusage", "other_disks");
        readers++;
        std::thread([job = job, path = root, others] {
            try { job->found = disk::scan(path, job->progress, others); }
            catch (const std::exception &e) { complain("reading a disk", e.what()); }
            job->done = true;
            readers--;
        }).detach();
        gtk_stack_set_visible_child_name(GTK_STACK(pages), "reading");
        gtk_spinner_start(GTK_SPINNER(spinner));
        set_label(counted, "Reading…"); set_label(at_label, root); set_label(status, "");
        show(space_bar, false);
        title("Disk Usage — " + root);
        stop(poll);
        poll = after(100, [this, at] { return watch(at); });
        sensitive();
    }

    bool watch(const Str &at)
    {
        if (!job) { poll = 0; return false; }
        if (!job->done) {
            set_label(counted, count_of(job->progress.files) + ", " + amount(job->progress.bytes));
            set_label(at_label, job->progress.where());
            return true;
        }
        poll = 0;
        gtk_spinner_stop(GTK_SPINNER(spinner));
        auto found = std::move(job->found);
        uint64_t unread = job->progress.unread;
        job.reset();
        if (!found) {
            alert(this, "That folder could not be read.", root);
            show_places();
            return false;
        }
        top = std::move(found);
        Node *again = top.get();                            // after a rescan, stay where you were
        if (at.size() > root.size())
            for (bool down = true; down;) {
                down = false;
                for (auto &k : again->kids) if (k->dir && (at == k->path() || at.starts_with(k->path() + "/"))) { again = k.get(); down = true; break; }
            }
        gtk_stack_set_visible_child_name(GTK_STACK(pages), "found");
        uint64_t used, free, whole;
        if (room(root, used, free, whole)) {
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(space_bar), (double)used / whole);
            gtk_progress_bar_set_text(GTK_PROGRESS_BAR(space_bar), fmt("%s free on the disk", amount(free)).c_str());
            show(space_bar);
        }
        here = nullptr;
        enter(again, false);
        if (unread) set_label(status, fmt("%s could not be read, so it is not counted. Some folders belong to the system or other people.", unread == 1 ? Str("One folder") : grouped(unread) + " folders"));
        gtk_widget_grab_focus(chart);
        return false;
    }

    void forget()
    {
        here = over = marked = nullptr; mark_kind = -1; back.clear(); shapes.clear();
        gtk_list_store_clear(store);
        top.reset();
    }

    void cancel(bool to_places = true)
    {
        if (!job) return;
        job->progress.stop = true; job.reset(); stop(poll);
        gtk_spinner_stop(GTK_SPINNER(spinner));
        if (to_places) show_places();
    }

    /* --- going about */
    void sensitive()
    {
        bool found = top && here && !job;
        gtk_widget_set_sensitive(back_btn.button, found && !back.empty());
        gtk_widget_set_sensitive(up_btn.button, found && here->parent);
        gtk_widget_set_sensitive(scan_btn.button, !root.empty() && !job);
        enable("back", found && !back.empty()); enable("up", found && here->parent); enable("rescan", !root.empty() && !job);
        for (auto *n : { "open-item", "reveal", "trash" }) enable(n, found && chosen());
    }

    void enter(Node *n, bool remember = true, const Shape *origin = nullptr)
    {
        if (!n || !n->dir || n == here) return;
        if (n->other_disk) { start(n->path()); return; }
        if (here && remember) back.push_back(here);
        from_w = from_h = 0;
        if (origin) {
            if (origin->form == Shape::BOX) { from_x = origin->x; from_y = origin->y; from_w = origin->w; from_h = origin->h; }
            else if (origin->form == Shape::CIRCLE) { from_x = origin->x - origin->outer; from_y = origin->y - origin->outer; from_w = from_h = origin->outer * 2; }
        }
        here = n; over = marked = nullptr; mark_kind = -1;
        move();
        show_crumbs(); fill(); say(); sensitive();
    }
    void up() { if (here && here->parent) enter(here->parent); }
    void go_back() { if (back.empty()) return; Node *n = back.back(); back.pop_back(); enter(n, false); }

    void show_crumbs()
    {
        clear(crumbs);
        Vec<Node *> way;
        for (Node *n = here; n; n = n->parent) way.push_back(n);
        std::reverse(way.begin(), way.end());
        size_t first = way.size() > 5 ? way.size() - 5 : 0;
        for (size_t i = first; i < way.size(); i++) {
            Node *n = way[i];
            if (i > first) pack(crumbs, label("›", "dim-label"), false, 2);
            Str name = !n->parent ? (n->name == ::home() ? Str("Home") : n->name == "/" ? Str("Computer") : base_name(n->name)) : n->name;
            if (i == first && first) name = "… " + name;
            GtkWidget *b = button(valid(cut(valid(name), 0, 28)), [this, n] { enter(n); });
            style(b, "du-crumb");
            gtk_widget_set_can_focus(b, false);
            pack(crumbs, b);
        }
        pack_end(crumbs, label(amount(here->size) + " in " + count_of(here->files), "aqua-strong"), false, 8);
        gtk_widget_show_all(crumbs);
    }

    /* --- the list */
    static Ref<GIcon> icon_of(const Node &n)
    {
        if (n.dir) return own(g_themed_icon_new(n.other_disk ? "drive-harddisk" : "folder"));
        char *type = g_content_type_guess(n.name.c_str(), nullptr, 0, nullptr);
        GIcon *i = g_content_type_get_icon(type);
        g_free(type);
        return own(i);
    }

    void row(GIcon *icon, const Str &name, int part, const Str &size, Node *n, int kind)
    {
        gtk_list_store_insert_with_values(store, nullptr, -1, ICON, icon, NAME, name.c_str(), PART, part, SIZE, size.c_str(), NODE, n, KIND, kind, -1);
    }

    void fill()
    {
        if (!here) return;
        filling = true;
        gtk_list_store_clear(store);
        auto part = [this](uint64_t n) { return here->size ? (int)std::min<uint64_t>(100, (n * 100 + here->size / 2) / here->size) : 0; };
        if (tab == FOLDER) {
            size_t n = 0;
            uint64_t rest = 0;
            for (auto &k : here->kids) {
                if (n++ >= 500) { rest += k->size; continue; }
                Str name = valid(k->name) + (k->unread ? "  (could not be read)" : k->other_disk ? "  (another disk)" : "");
                row(icon_of(*k).p, name, part(k->size), k->other_disk ? Str("—") : amount(k->size), k.get(), -1);
            }
            if (n > 500) row(nullptr, fmt("and %d smaller items", n - 500), part(rest), amount(rest), nullptr, -1);
        } else if (tab == LARGEST) {
            for (Node *f : disk::largest_files(here, 200)) {
                Str where = f->parent == here ? Str() : "  —  " + rel_path(f->parent->path(), here->path());
                row(icon_of(*f).p, valid(f->name + where), part(f->size), amount(f->size), f, -1);
            }
        } else {
            auto all = disk::by_kind(here);
            Vec<int> order;
            for (int k = 0; k < disk::KINDS; k++) if (all[k].second) order.push_back(k);
            std::sort(order.begin(), order.end(), [&](int a, int b) { return all[a].first > all[b].first; });
            for (int k : order) row(swatch(KIND_COLOURS[k]).p, fmt("%s (%s)", disk::KIND_NAMES[k], grouped(all[k].second)), part(all[k].first), amount(all[k].first), nullptr, k);
        }
        filling = false;
    }

    static Ref<GIcon> swatch(const RGB &c)
    {
        GdkPixbuf *p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, true, 8, 14, 14);
        gdk_pixbuf_fill(p, (guint32)(c[0] * 255) << 24 | (guint32)(c[1] * 255) << 16 | (guint32)(c[2] * 255) << 8 | 0xff);
        return own(G_ICON(p));
    }

    bool row_at(GtkTreeIter &it, Node *&n, int &kind)
    {
        GtkTreeModel *m;
        if (!gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(list)), &m, &it)) return false;
        gtk_tree_model_get(m, &it, NODE, &n, KIND, &kind, -1);
        return true;
    }

    void chose()
    {
        if (filling) return;
        GtkTreeIter it;
        Node *n = nullptr;
        int kind = -1;
        if (!row_at(it, n, kind)) { n = nullptr; kind = -1; }
        marked = n; mark_kind = kind;
        redraw(); say(); sensitive();
    }

    bool list_press(GdkEventButton *e)
    {
        if (e->button != 3) return false;
        GtkTreePath *path = nullptr;
        if (!gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(list), (int)e->x, (int)e->y, &path, nullptr, nullptr, nullptr)) return true;
        gtk_tree_view_set_cursor(GTK_TREE_VIEW(list), path, nullptr, false);
        gtk_tree_path_free(path);
        if (chosen()) menu(e);
        return true;
    }

    /* --- the picture */
    void set_look(const Str &v)
    {
        if (v == view) return;
        view = v; conf.set("diskusage", "view", v); set_state("view", v);
        for (int i = 0; i < 3; i++) if (v == (i == 0 ? "rings" : i == 1 ? "boxes" : "bubbles")) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(views[i]), true);
        from_w = from_h = 0; over = nullptr;
        if (here) move();
    }

    void redraw() { gtk_widget_queue_draw(chart); }
    void move()
    {
        bool animate = conf.flag("appearance", "animations", true);
        begun = animate ? monotonic() : 0;
        if (animate && !tick) tick = gtk_widget_add_tick_callback(chart, [](GtkWidget *, GdkFrameClock *, gpointer self) -> gboolean {
            Usage *u = (Usage *)self;
            u->redraw();
            if (monotonic() - u->begun < .4) return true;
            u->tick = 0;
            return false;
        }, this, nullptr);
        redraw();
    }

    void lay_out(int W, int H)
    {
        double cx = W / 2., cy = H / 2., r = std::max(10., std::min(W, H) / 2. - 10);
        if (view == "boxes") shapes = disk::boxes(here, 6, 6, W - 12, H - 12);
        else if (view == "bubbles") shapes = disk::bubbles(here, cx, cy, r);
        else shapes = disk::rings(here, cx, cy, r);
    }

    static void trace(cairo_t *cr, const Shape &s, double grow = 1)
    {
        cairo_new_path(cr);
        if (s.form == Shape::BOX) rounded(cr, s.x + .5, s.y + .5, std::max(1., s.w - 1), std::max(1., s.h - 1), std::min(4., std::min(s.w, s.h) / 4));
        else if (s.form == Shape::CIRCLE) cairo_arc(cr, s.x, s.y, s.outer, 0, 2 * M_PI);
        else {
            double a = s.from * grow - M_PI / 2, b = s.to * grow - M_PI / 2;
            cairo_arc(cr, s.x, s.y, s.outer, a, b);
            cairo_arc_negative(cr, s.x, s.y, s.inner, b, a);
            cairo_close_path(cr);
        }
    }

    static void words(cairo_t *cr, GtkWidget *w, const Str &text, double cx, double y, double width, double size, bool bold, const RGB &c)
    {
        PangoLayout *l = gtk_widget_create_pango_layout(w, text.c_str());
        PangoFontDescription *f = pango_font_description_from_string("DejaVu Sans");
        pango_font_description_set_absolute_size(f, size * PANGO_SCALE);
        if (bold) pango_font_description_set_weight(f, PANGO_WEIGHT_BOLD);
        pango_layout_set_font_description(l, f);
        pango_layout_set_width(l, (int)(width * PANGO_SCALE));
        pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_MIDDLE);
        pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
        if (c[0] < .2 && c[1] < .2) {                       // dark names are pressed into the gel
            cairo_set_source_rgba(cr, 1, 1, 1, .55);
            cairo_move_to(cr, cx - width / 2, y + 1);
            pango_cairo_show_layout(cr, l);
        }
        rgb(cr, c);
        cairo_move_to(cr, cx - width / 2, y);
        pango_cairo_show_layout(cr, l);
        pango_font_description_free(f);
        g_object_unref(l);
    }

    bool lit(const Shape &s) const { return s.node && (s.node == over || s.node == marked); }

    static RGB toward(const RGB &c, double white) { return { c[0] + (1 - c[0]) * white, c[1] + (1 - c[1]) * white, c[2] + (1 - c[2]) * white }; }
    static RGB deeper(const RGB &c, double k) { return { c[0] * k, c[1] * k, c[2] * k }; }

    /* what lies under them all, so that they stand out from the page */
    static void shade(cairo_t *cr, const disk::Shapes &all, double grow)
    {
        for (const Shape &s : all) {
            if (s.level) continue;
            for (int i = 1; i <= 3; i++) {
                cairo_save(cr); cairo_translate(cr, 0, i * 1.3);
                trace(cr, s, grow);
                cairo_set_source_rgba(cr, 0, 0, .1, .055); cairo_fill(cr);
                cairo_restore(cr);
            }
        }
    }

    /* The shape that was traced, as a drop of coloured gel: lit from above, glowing below. */
    void gel(cairo_t *cr, const Shape &s, const RGB &c, double a, bool night) const
    {
        cairo_path_t *path = cairo_copy_path(cr);
        cairo_save(cr);
        cairo_clip(cr);
        double gloss = night ? .6 : 1;
        if (s.form == Shape::ARC) {                             // a glass tube bent round the middle
            Gradient g(s.x, s.y, s.inner, s.x, s.y, s.outer);
            g.stop(0, deeper(c, .80), a).stop(.18, c, a).stop(.55, toward(c, .10), a).stop(.86, toward(c, .42), a).stop(1, toward(c, .12), a).use(cr);
            cairo_paint(cr);
            Gradient h(0, s.y - s.outer, 0, s.y + s.outer);      // one light for the whole wheel
            h.stop(0, 1, 1, 1, .62 * gloss * a).stop(.34, 1, 1, 1, .22 * gloss * a).stop(.5, 1, 1, 1, 0).stop(.72, 0, 0, .15, .06 * a).stop(1, 1, 1, 1, .34 * gloss * a).use(cr);
            cairo_paint(cr);
        } else if (s.form == Shape::BOX) {
            bool holds = s.node && s.node->dir && s.w > 26 && s.h > 30 && s.level < 2;
            Gradient g(0, s.y, 0, s.y + s.h);
            g.stop(0, deeper(c, .86), a).stop(.5, c, a).stop(1, toward(c, .45), a).use(cr);
            cairo_paint(cr);
            double cap = holds ? std::min(13., s.h * .5) : std::min(s.h * .46, 34.);
            if (cap > 3 && s.w > 8) {
                double inset = std::min(3., s.w / 10);
                rounded(cr, s.x + inset, s.y + 1.5, s.w - 2 * inset, cap, std::min(5., cap / 2));
                Gradient h(0, s.y + 1.5, 0, s.y + 1.5 + cap);
                h.stop(0, 1, 1, 1, .85 * gloss * a).stop(1, 1, 1, 1, .12 * gloss * a).use(cr);
                cairo_fill(cr);
            }
        } else {
            double r = s.outer;
            bool holds = s.node && s.node->dir && !s.level;     // clear, to see those inside
            Gradient g(s.x, s.y + r * .55, r * .05, s.x, s.y, r);
            g.stop(0, toward(c, .55), a * (holds ? .45 : 1)).stop(.6, c, a * (holds ? .42 : 1)).stop(1, deeper(c, .68), a * (holds ? .8 : 1)).use(cr);
            cairo_paint(cr);
            cairo_save(cr);
            cairo_translate(cr, s.x, s.y - r * (holds ? .70 : .52)); cairo_scale(cr, holds ? .55 : .70, holds ? .24 : .42);
            cairo_new_path(cr); cairo_arc(cr, 0, 0, r, 0, 2 * M_PI);
            Gradient h(0, -r, 0, r);
            h.stop(0, 1, 1, 1, .95 * gloss * a).stop(1, 1, 1, 1, .04 * gloss * a).use(cr);
            cairo_fill(cr);
            cairo_restore(cr);
        }
        cairo_restore(cr);
        cairo_new_path(cr);
        cairo_append_path(cr, path);
        cairo_path_destroy(path);
        if (lit(s)) { rgb(cr, accent().deep); cairo_set_line_width(cr, 2.5); }
        else { rgba(cr, deeper(c, night ? .35 : .58), .85 * a); cairo_set_line_width(cr, 1); }
        cairo_stroke(cr);
    }

    /* the middle of the rings: a clear white drop */
    static void orb(cairo_t *cr, double x, double y, double r, bool night)
    {
        cairo_new_path(cr); cairo_arc(cr, x, y + 2, r + 1, 0, 2 * M_PI); cairo_set_source_rgba(cr, 0, 0, .1, .16); cairo_fill(cr);
        cairo_arc(cr, x, y, r, 0, 2 * M_PI);
        Gradient g(0, y - r, 0, y + r);
        if (night) g.stop(0, .36, .38, .42).stop(.5, .19, .20, .23).stop(1, .34, .37, .43);
        else g.stop(0, .86, .88, .92).stop(.5, .95, .96, .98).stop(1, 1, 1, 1);
        g.use(cr); cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, .35, .38, .46, .75); cairo_set_line_width(cr, 1); cairo_stroke(cr);
        cairo_save(cr);
        cairo_translate(cr, x, y - r * .55); cairo_scale(cr, .72, .40);
        cairo_arc(cr, 0, 0, r, 0, 2 * M_PI);
        Gradient h(0, -r, 0, r);
        h.stop(0, 1, 1, 1, night ? .30 : .95).stop(1, 1, 1, 1, 0).use(cr); cairo_fill(cr);
        cairo_restore(cr);
    }

    void draw(cairo_t *cr)
    {
        int W = gtk_widget_get_allocated_width(chart), H = gtk_widget_get_allocated_height(chart);
        bool night = dark();
        rgb(cr, night ? RGB{ .14, .15, .17 } : RGB{ .975, .98, .99 }); cairo_paint(cr);
        if (pinstripes()) {
            cairo_set_source_rgba(cr, night ? 1 : .35, night ? 1 : .45, night ? 1 : .65, night ? .03 : .07);
            for (int y = 0; y < H; y += 4) cairo_rectangle(cr, 0, y, W, 2);
            cairo_fill(cr);
        }
        if (!here) return;
        lay_out(W, H);
        if (shapes.empty()) { words(cr, chart, "There is nothing in this folder.", W / 2., H / 2. - 8, W - 20, 13, false, ink()); return; }
        double t = begun ? std::min(1., (monotonic() - begun) / .35) : 1, ease = 1 - std::pow(1 - t, 3);
        cairo_save(cr);
        double grow = 1;
        if (t < 1) {
            if (view == "rings") { grow = ease; cairo_translate(cr, W / 2., H / 2.); double k = .7 + .3 * ease; cairo_scale(cr, k, k); cairo_translate(cr, -W / 2., -H / 2.); }
            else if (from_w > 0) {                          // out of the box or bubble that was clicked
                double x = from_x * (1 - ease), y = from_y * (1 - ease), kx = from_w / W + (1 - from_w / W) * ease, ky = from_h / H + (1 - from_h / H) * ease;
                cairo_translate(cr, x, y); cairo_scale(cr, kx, ky);
            } else { cairo_translate(cr, W / 2., H / 2.); double k = .6 + .4 * ease; cairo_scale(cr, k, k); cairo_translate(cr, -W / 2., -H / 2.); }
        }
        shade(cr, shapes, grow);
        for (const Shape &s : shapes) {
            RGB c = !s.node ? (night ? RGB{ .36, .38, .43 } : RGB{ .72, .76, .83 }) : colour == "kind" ? KIND_COLOURS[s.node->kind] : wheel(s.turn, s.level);
            if (colour == "kind" && s.node && s.node->dir) c = night ? deeper(c, .78) : toward(c, .22);
            double alpha = mark_kind >= 0 && !(s.node && !s.node->dir && s.node->kind == mark_kind) ? (s.node && s.node->dir ? .25 : .12) : 1;
            if (lit(s)) c = toward(c, .22);
            trace(cr, s, grow);
            gel(cr, s, c, alpha, night);
        }
        const RGB black{ .08, .08, .12 };
        for (const Shape &s : shapes) {                     // the names, over all of it
            if (!s.node || mark_kind >= 0) continue;
            Str name = valid(s.node->name);
            if (s.form == Shape::BOX) {
                bool holds = s.node->dir && s.w > 26 && s.h > 30 && s.level < 2 && !s.node->kids.empty();
                if (s.w > 50 && holds && s.h > 44) words(cr, chart, name + "  " + amount(s.node->size), s.x + s.w / 2, s.y + 2, s.w - 8, 10, true, black);
                else if (!holds && s.w > 46 && s.h > 16) {
                    words(cr, chart, name, s.x + s.w / 2, s.y + s.h / 2 - (s.h > 32 ? 13 : 7), s.w - 6, 10, false, black);
                    if (s.h > 32) words(cr, chart, amount(s.node->size), s.x + s.w / 2, s.y + s.h / 2 + 1, s.w - 6, 9.5, false, black);
                }
            } else if (s.form == Shape::CIRCLE) {
                bool holds = !s.level && s.node->dir && s.outer > 22 && !s.node->kids.empty();
                if (s.outer < (holds ? 34 : 24)) continue;
                if (holds) { words(cr, chart, name, s.x, s.y - s.outer + 4, s.outer * 1.2, 10.5, true, ink()); continue; }
                words(cr, chart, name, s.x, s.y - 12, s.outer * 1.7, 10, false, black);
                words(cr, chart, amount(s.node->size), s.x, s.y + 2, s.outer * 1.7, 9.5, false, black);
            } else if (s.level < 2 && t >= 1) {
                double mid = (s.from + s.to) / 2 - M_PI / 2, r = (s.inner + s.outer) / 2, span = (s.to - s.from) * r, band = s.outer - s.inner;
                if (span > 34 && band > 22) words(cr, chart, name, s.x + r * std::cos(mid), s.y + r * std::sin(mid) - 7, std::min(band * 1.5, std::max(36., span * .9)), 9.5, false, black);
            }
        }
        if (view == "rings") {
            if (shapes[0].inner > 8) orb(cr, shapes[0].x, shapes[0].y, shapes[0].inner - 4, night);
            Node *n = over ? over : marked ? marked : here;
            double hole = shapes[0].inner, cx = shapes[0].x, cy = shapes[0].y;
            if (hole > 26) {
                words(cr, chart, valid(n->parent ? n->name : base_name(n->name).empty() ? n->name : base_name(n->name)), cx, cy - 24, hole * 1.6, 11, false, ink());
                words(cr, chart, amount(n->size), cx, cy - 8, hole * 1.8, std::min(22., hole * .3), true, ink());
                words(cr, chart, n != here ? percent(n->size, here->size) : here->parent ? Str("▲ Up") : count_of(here->files), cx, cy + 18, hole * 1.6, 10, false, ink());
            }
        }
        cairo_restore(cr);
    }

    Shape *shape_at(double x, double y)
    {
        for (size_t i = shapes.size(); i--;) if (shapes[i].hit(x, y)) return &shapes[i];
        return nullptr;
    }

    void point(double x, double y)
    {
        Shape *s = shape_at(x, y);
        Node *n = s ? s->node : nullptr;
        if (n == over) return;
        over = n;
        redraw(); say();
    }

    void say()
    {
        Node *n = over ? over : marked;
        if (!n || !here) { set_label(status, here ? valid(here->path()) : ""); return; }
        set_label(status, valid(fmt("%s — %s, %s of this folder%s", n->path(), amount(n->size), percent(n->size, here->size), n->dir ? ", " + count_of(n->files) : Str())));
    }

    bool press(GdkEventButton *e)
    {
        if (!here || e->type != GDK_BUTTON_PRESS) return false;
        gtk_widget_grab_focus(chart);
        Shape *s = shape_at(e->x, e->y);
        if (e->button == 8) { go_back(); return true; }
        if (!s) {
            int W = gtk_widget_get_allocated_width(chart), H = gtk_widget_get_allocated_height(chart);
            if (e->button == 1 && view == "rings" && !shapes.empty() && std::hypot(e->x - W / 2., e->y - H / 2.) < shapes[0].inner) up();
            return true;
        }
        if (!s->node) return true;
        if (e->button == 3) { select(s->node); menu(e); }
        else if (e->button == 1) {
            if (s->node->dir) { Shape from = *s; enter(s->node, true, &from); }
            else select(s->node);
        }
        return true;
    }

    void select(Node *n)
    {
        marked = n; mark_kind = -1;
        GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(list));
        filling = true;
        gtk_tree_selection_unselect_all(sel);
        GtkTreeModel *m = GTK_TREE_MODEL(store.p);
        GtkTreeIter it;
        for (bool more = gtk_tree_model_get_iter_first(m, &it); more; more = gtk_tree_model_iter_next(m, &it)) {
            Node *x = nullptr;
            gtk_tree_model_get(m, &it, NODE, &x, -1);
            if (x != n) continue;
            gtk_tree_selection_select_iter(sel, &it);
            GtkTreePath *p = gtk_tree_model_get_path(m, &it);
            gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(list), p, nullptr, false, 0, 0);
            gtk_tree_path_free(p);
            break;
        }
        filling = false;
        redraw(); say(); sensitive();
    }

    /* --- what can be done with one of them */
    Node *chosen() const { return marked; }

    void menu(const GdkEventButton *e)
    {
        Node *n = chosen();
        if (!n) return;
        popup(widget(), { { n->dir ? "Look Inside" : "Open", "win.open-item" }, { "Show in Finder", "win.reveal" }, { "Copy Path", "win.copy" }, nullptr, { "Move to Trash…", "win.trash" } }, e);
    }

    void open_item()
    {
        Node *n = chosen();
        if (!n) return;
        if (n->dir) { enter(n); return; }
        spawn({ "xdg-open", n->path() });
    }
    void reveal() { if (Node *n = chosen()) spawn({ "cheetah-finder", "--reveal", n->path() }); }
    void act_copy() override { if (Node *n = chosen()) copy_text(n->path()); else if (here) copy_text(here->path()); }

    void trash()
    {
        Node *n = chosen();
        if (!n || !n->parent) return;
        Str path = n->path(), name = valid(n->name);
        if (path == ::home() || (::home() + "/").starts_with(path + "/")) { alert(this, fmt("“%s” cannot be moved to the Trash.", name), "Your home folder is in it."); return; }
        if (n->other_disk) { alert(this, fmt("“%s” cannot be moved to the Trash.", name), "Another disk is mounted there."); return; }
        if (path.starts_with(user_data() + "/Trash/") || path == user_data() + "/Trash") { alert(this, fmt("“%s” is in the Trash already.", name), "Empty the Trash to free the room it takes."); show(empty_btn); return; }
        alert(this, fmt("Move “%s” to the Trash?", name), fmt("%s\n%s%s. The room is free once you empty the Trash.", valid(path), amount(n->size), n->dir ? " in " + count_of(n->files) : Str()),
              { .buttons = { "Cancel", "Move to Trash" }, .icon = "edit-delete-aqua", .def = "Cancel" },
              [me = Keep<Usage>(this), path](Str b) { if (b == "Move to Trash" && !me->gone) me->do_trash(path); });
    }

    void do_trash(const Str &path)
    {
        Node *n = find(path);                               // it may have been read again while you were asked
        if (!n) return;
        auto f = own(g_file_new_for_path(path.c_str()));
        Err e;
        if (!g_file_trash(f, nullptr, &e)) { alert(this, fmt("“%s” could not be moved to the Trash.", valid(n->name)), e.text()); return; }
        if (here->inside(n)) here = n->parent;
        if (over && over->inside(n)) over = nullptr;
        if (marked && marked->inside(n)) marked = nullptr;
        std::erase_if(back, [n](Node *x) { return x->inside(n); });
        shapes.clear();
        disk::take_out(n);
        show_crumbs(); fill(); redraw(); sensitive();
        show(empty_btn);
        set_label(status, "Moved to the Trash. Empty the Trash to free the room.");
    }

    Node *find(const Str &path)
    {
        Node *n = top.get();
        while (n && n->path() != path) {
            Node *next = nullptr;
            for (auto &k : n->kids) { Str p = k->path(); if (path == p || (k->dir && path.starts_with(p + "/"))) { next = k.get(); break; } }
            n = next;
        }
        return n;
    }
};

struct DiskUsage : App {
    DiskUsage() { ident = "org.cheetah.DiskUsage"; name = "Disk Usage"; icon = "cheetah-disk-usage"; blurb = "Shows what takes up the room on your disks."; help_topic = "apps"; create(G_APPLICATION_HANDLES_COMMAND_LINE); }
    void actions() override { act("new-window", [this] { new Usage(this, ""); }); }
    Items menus() override
    {
        return { { "File", Items{ { "New Window", "app.new-window", "<Primary>n" }, { "Open Folder…", "win.open", "<Primary>o" }, { "Disks", "win.places" }, nullptr, { "Show in Finder", "win.reveal" }, { "Move to Trash…", "win.trash", "<Primary>Delete" }, nullptr, { "Rescan", "win.rescan", "<Primary>r" }, { "Close", "win.close", "<Primary>w" } } },
                 { "Edit", Items{ { "Copy Path", "win.copy", "<Primary>c" } } },
                 { "View", Items{ { "Rings", "win.view::rings", "<Primary>1" }, { "Boxes", "win.view::boxes", "<Primary>2" }, { "Bubbles", "win.view::bubbles", "<Primary>3" }, nullptr,
                                  { "Colour by Folder", "win.colour::folder" }, { "Colour by Kind of File", "win.colour::kind" }, nullptr, { "Include Other Disks", "win.other-disks" }, { "Show or Hide Toolbar", "win.toggle-toolbar" } } },
                 { "Go", Items{ { "Back", "win.back", "<Alt>Left" }, { "Enclosing Folder", "win.up", "<Alt>Up" }, { "Home", "win.home", "<Primary><Shift>h" } } },
                 ::WINDOW, HELP };
    }
    void shutdown() override { for (double end = monotonic() + 2; readers && monotonic() < end;) g_usleep(5000); }
    void activate() override { auto v = windows(); if (v.empty()) new Usage(this, ""); else gtk_window_present(v[0]); }
    int command_line(GApplicationCommandLine *cl, const Strs &args) override
    {
        Str path;
        for (auto &a : args) if (!a.starts_with("--")) {
            auto f = own(g_application_command_line_create_file_for_arg(cl, a.c_str()));
            path = take(g_file_get_path(f));
        }
        if (has(args, "--new-window")) new Usage(this, path);
        else if (path.empty()) activate();
        else new Usage(this, path);
        return 0;
    }
};

PROGRAM(DiskUsage)
